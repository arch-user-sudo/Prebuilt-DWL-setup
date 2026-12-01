/* hud.c - wayland surface, shared-memory buffers, canvas, scheduler,
 * and layout.  This is the only place that talks to the compositor;
 * every module is decoupled behind the Module interface.
 */
#include "hud.h"
#include "ui.h"
#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <math.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

static HUD *g_hud;

/* ------------------------------------------------------------------ */
/* monotonic ms                                                       */
static uint64_t
mono_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ */
/* shm                                                                 */
static int
create_shm(size_t size)
{
	int fd = -1;

#ifdef __NR_memfd_create
	fd = (int)syscall(__NR_memfd_create, "jthub", MFD_CLOEXEC);
#endif
	if (fd < 0) {
		char name[32];
		snprintf(name, sizeof name, "/jthub-%ld",
		         (long)getpid());
		fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd >= 0)
			shm_unlink(name);
	}

	if (fd >= 0 && ftruncate(fd, (off_t)size) == -1) {
		close(fd);
		fd = -1;
	}
	return fd;
}

static void
shm_format(void *data, struct wl_shm *shm, uint32_t format)
{
	HUD *h = data;

	(void)shm;
	if (h->nformats < (int)(sizeof h->formats / sizeof h->formats[0]))
		h->formats[h->nformats++] = format;
}

static const struct wl_shm_listener shm_listener = {
	shm_format,
};

/* modern fourcc codes (this system's old wayland header only knows the
 * legacy small-integer codes, so define the fourcc values ourselves) */
#define FMT_ARGB8888 0x34325241u /* 'ARGB' little-endian */
#define FMT_XRGB8888 0x34325258u /* 'XRGB' little-endian */

static bool
has_shm_format(HUD *h, uint32_t fmt)
{
	for (int i = 0; i < h->nformats; i++)
		if (h->formats[i] == fmt)
			return true;
	return false;
}

static void
pick_shm_format(HUD *h)
{
	/* prefer a true alpha format so the background can stay
	 * transparent; accept the compositor's actual advertisement. */
	if (has_shm_format(h, FMT_ARGB8888))
		h->shm_fmt = FMT_ARGB8888;
	else if (has_shm_format(h, 0)) /* legacy ARGB8888 (pre-fourcc) */
		h->shm_fmt = 0;
	else if (has_shm_format(h, FMT_XRGB8888))
		h->shm_fmt = FMT_XRGB8888;
	else
		h->shm_fmt = FMT_ARGB8888;
}

static void
buffer_release(void *data, struct wl_buffer *wl_buffer)
{
	struct Buffer *b = data;

	(void)wl_buffer;
	b->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

static bool
buffer_create(struct Buffer *b, HUD *h, int w, int hgt)
{
	size_t stride = (size_t)w * 4;
	size_t size   = stride * (size_t)hgt;
	int fd = create_shm(size);
	void *data;

	if (fd < 0)
		return false;

	data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return false;
	}

	struct wl_shm_pool *pool =
	    wl_shm_create_pool(h->shm, fd, (int)size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, w, hgt,
	    (int)stride, h->shm_fmt);
	wl_shm_pool_destroy(pool);
	close(fd); /* memfd stays alive through the mmap */

	memset(data, 0, size);
	b->data = data;
	b->w = w;
	b->h = hgt;
	b->stride = (int)stride;
	b->busy = false;
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	return true;
}

void
buffer_destroy(struct Buffer *b)
{
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->data)
		munmap(b->data, (size_t)b->stride * (size_t)b->h);
	memset(b, 0, sizeof *b);
}

/* ------------------------------------------------------------------ */
/* wayland listeners                                                   */
static void
registry_global(void *data, struct wl_registry *reg,
                uint32_t name, const char *iface, uint32_t version)
{
	HUD *h = data;

	if (!strcmp(iface, wl_compositor_interface.name)) {
		h->compositor = wl_registry_bind(reg, name,
		    &wl_compositor_interface, version < 4 ? version : 4);
	} else if (!strcmp(iface, wl_shm_interface.name)) {
		h->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
		wl_shm_add_listener(h->shm, &shm_listener, h);
	} else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) {
		h->shell = wl_registry_bind(reg, name,
		    &zwlr_layer_shell_v1_interface, 1);
	}
}

static void
registry_global_remove(void *data, struct wl_registry *reg, uint32_t name)
{
	(void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
	registry_global,
	registry_global_remove,
};

/* ------------------------------------------------------------------ */
/* geometry/layout                                                     */
void
hud_layout(HUD *h)
{
	int W = h->width, H = h->height;
	Module *clock = NULL, *date = NULL;
	Module *lanes[NUM_MODULES];
	size_t nl = 0;
	int lane_w, lane_x, lane_y;

	for (size_t i = 0; i < h->nmod; i++) {
		Module *m = h->mod[i];

		if (!strcmp(m->name, "clock"))
			clock = m;
		else if (!strcmp(m->name, "date"))
			date = m;
		else if (m->label)
			lanes[nl++] = m;
	}

	if (clock)
		clock->region = (Region){ 0,
		    (int)(H * clock_y_frac), W,
		    (int)ui_font_height(h->cr, clock_font_size, true) + 4 };

	if (date)
		date->region = (Region){ 0,
		    (int)(H * date_y_frac), W,
		    (int)ui_font_height(h->cr, date_font_size, false) + 4 };

	lane_w = (int)(W * lane_ratio);
	if (lane_w > lane_max_w)
		lane_w = lane_max_w;
	if (lane_w < 8)
		lane_w = 8;
	lane_x = (W - lane_w) / 2;
	lane_y = (int)(H * usage_y_frac);
	for (size_t i = 0; i < nl; i++) {
		lanes[i]->region = (Region){ lane_x, lane_y, lane_w, lane_h };
		lane_y += lane_h + lane_v_gap;
	}
}

/* ------------------------------------------------------------------ */
/* layersurface configure: (re)create buffers/canvas on first map or
 * on output resize, then schedule a full repaint. */
static void
layer_configure(void *data, struct zwlr_layer_surface_v1 *layer,
                uint32_t serial, uint32_t w, uint32_t hgt)
{
	HUD *h = data;

	zwlr_layer_surface_v1_ack_configure(layer, serial);

	if (!h->ready || (int)w != h->width || (int)hgt != h->height) {
		h->width  = (int)w;
		h->height = (int)hgt;

		if (h->cr) {
			cairo_destroy(h->cr);
			h->cr = NULL;
		}
		if (h->cbuf) {
			cairo_surface_destroy(h->cbuf);
			h->cbuf = NULL;
		}
		buffer_destroy(&h->bufs[0]);
		buffer_destroy(&h->bufs[1]);

		if (!buffer_create(&h->bufs[0], h, h->width, h->height) ||
		    !buffer_create(&h->bufs[1], h, h->width, h->height)) {
			fprintf(stderr, "hud: failed to allocate framebuffers\n");
			hud_stop(h);
			return;
		}

		h->cbuf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		                                      h->width, h->height);
		h->cr = cairo_create(h->cbuf);
		h->cur = 0;
		hud_layout(h);

		for (size_t i = 0; i < h->nmod; i++)
			h->mod[i]->dirty = true;
		h->ready = true;
	}
	h->pending = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = NULL,
};

/* ------------------------------------------------------------------ */
/* painting                                                            */
static void
blit_region(HUD *h, struct Buffer *b, const Region *r)
{
	cairo_surface_t *sc = cairo_get_target(h->cr);
	unsigned char *canvas = cairo_image_surface_get_data(sc);
	int stride = cairo_image_surface_get_stride(sc);
	unsigned char *dst = (unsigned char *)b->data +
	    (size_t)r->y * (size_t)b->stride + (size_t)r->x * 4;
	const unsigned char *src = canvas +
	    (size_t)r->y * (size_t)stride + (size_t)r->x * 4;

	for (int yy = 0; yy < r->h; yy++) {
		memcpy(dst, src, (size_t)r->w * 4);
		dst += b->stride;
		src += stride;
	}
}

/* Rasterize every dirty module onto the canvas, clipped to its region.
 * Each module draw() receives a context translated to its region origin. */
void
hud_render(HUD *h)
{
	for (size_t i = 0; i < h->nmod; i++) {
		Module *m = h->mod[i];

		if (!m->dirty)
			continue;

		cairo_save(h->cr);
		cairo_reset_clip(h->cr);
		cairo_rectangle(h->cr, m->region.x, m->region.y,
		                m->region.w, m->region.h);
		cairo_clip(h->cr);
		cairo_translate(h->cr, m->region.x, m->region.y);
		m->draw(m, h->cr);
		cairo_restore(h->cr);
		m->dirty = false;
	}
}

static void
hud_paint(HUD *h)
{
	static Region damage[NUM_MODULES];
	size_t nd = 0;
	int idx = -1;

	if (!h->ready)
		return;

	/* pick a free buffer, preferring to alternate */
	for (int i = 0; i < 2; i++) {
		int cand = (h->cur + 1 + i) % 2;
		if (!h->bufs[cand].busy) {
			idx = cand;
			break;
		}
	}
	if (idx < 0) { /* both in flight: wait for a release */
		h->pending = true;
		return;
	}

	struct Buffer *b = &h->bufs[idx];

	for (size_t i = 0; i < h->nmod; i++)
		if (h->mod[i]->dirty)
			damage[nd++] = h->mod[i]->region;

	hud_render(h);
	if (nd == 0)
		return;

	for (size_t i = 0; i < nd; i++)
		blit_region(h, b, &damage[i]);

	wl_surface_attach(h->surface, b->wl, 0, 0);
	for (size_t i = 0; i < nd; i++)
		wl_surface_damage_buffer(h->surface,
		    damage[i].x, damage[i].y, damage[i].w, damage[i].h);
	wl_surface_commit(h->surface);
	b->busy = true;
	h->cur = idx;
	wl_display_flush(h->dpy);
}

/* ------------------------------------------------------------------ */
/* module lifecycle + scheduler                                        */
void
hud_init_modules(HUD *h)
{
	uint64_t now = mono_ms();

	h->nmod = 0;
	h->mod = calloc(NUM_MODULES, sizeof *h->mod);
	if (!h->mod) {
		fprintf(stderr, "hud: calloc failed\n");
		hud_stop(h);
		return;
	}

	for (size_t i = 0; i < NUM_MODULES; i++) {
		Module *m = modules[i].spawn();

		if (!m)
			continue;
		m->name = modules[i].name;
		m->label = modules[i].label;
		m->interval_ms = modules[i].interval_ms;
		m->next_ms = now + 10; /* first paint almost immediately */
		if (m->init && !m->init(m)) {
			fprintf(stderr, "hud: init failed for '%s'\n", m->name);
			continue;
		}
		h->mod[h->nmod++] = m;
	}
}

int
hud_run(HUD *h)
{
	while (h->running) {
		uint64_t now = mono_ms();
		uint64_t next = UINT64_MAX;
		int timeout;

		for (size_t i = 0; i < h->nmod; i++)
			if (h->mod[i]->next_ms < next)
				next = h->mod[i]->next_ms;
		/* never sleep longer than a second */
		if (next > now + 1000)
			next = now + 1000;
		timeout = next > now ? (int)(next - now) : 0;

		struct pollfd pfd = { wl_display_get_fd(h->dpy), POLLIN, 0 };
		int n = poll(&pfd, 1, timeout);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "hud: poll: %s\n", strerror(errno));
			break;
		}
		if (n > 0 && wl_display_dispatch(h->dpy) == -1) {
			fprintf(stderr, "hud: wayland connection lost\n");
			break;
		}
		wl_display_flush(h->dpy);

		now = mono_ms();
		for (size_t i = 0; i < h->nmod; i++) {
			Module *m = h->mod[i];

			if (now < m->next_ms)
				continue;
			if (m->update(m))
				m->dirty = true;
			m->next_ms = now + m->interval_ms;
		}

		if (h->pending) {
			h->pending = false;
			hud_paint(h);
		} else {
			bool any = false;
			for (size_t i = 0; i < h->nmod; i++)
				if (h->mod[i]->dirty) {
					any = true;
					break;
				}
			if (any)
				hud_paint(h);
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
static void
on_signal(int signo)
{
	(void)signo;
	if (g_hud)
		g_hud->running = false;
}

void
hud_stop(HUD *h)
{
	h->running = false;
}

HUD *
hud_new(HUD *h)
{
	struct sigaction act;

	memset(&act, 0, sizeof act);
	act.sa_handler = on_signal;
	sigaction(SIGINT, &act, NULL);
	sigaction(SIGTERM, &act, NULL);

	h->dpy = wl_display_connect(NULL);
	if (!h->dpy) {
		fprintf(stderr, "hud: unable to connect to wayland\n");
		return NULL;
	}

	h->reg = wl_display_get_registry(h->dpy);
	wl_registry_add_listener(h->reg, &registry_listener, h);
	wl_display_roundtrip(h->dpy);

	if (!h->compositor || !h->shm || !h->shell) {
		fprintf(stderr, "hud: compositor lacks required globals "
		        "(wl_compositor, wl_shm, zwlr_layer_shell_v1)\n");
		return NULL;
	}

	h->surface = wl_compositor_create_surface(h->compositor);

	g_hud = h;
	h->layer = zwlr_layer_shell_v1_get_layer_surface(h->shell,
	    h->surface, NULL,
	    ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "jthub");
	zwlr_layer_surface_v1_add_listener(h->layer, &layer_listener, h);

	zwlr_layer_surface_v1_set_anchor(h->layer,
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(h->layer, 0);
	zwlr_layer_surface_v1_set_margin(h->layer, 0, 0, 0, 0);
	zwlr_layer_surface_v1_set_keyboard_interactivity(h->layer,
	    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

	/* pointer/click pass-through: empty input region */
	struct wl_region *inputs =
	    wl_compositor_create_region(h->compositor);
	wl_surface_set_input_region(h->surface, inputs);
	wl_region_destroy(inputs);

	wl_surface_commit(h->surface);

	/* Ensure the commit reaches the compositor and we receive the initial
	 * configure before entering the event loop.  Without this, the commit
	 * sits in libwayland's output buffer until the first dispatch call,
	 * but the poll() loop never fires POLLIN because the server never saw
	 * the commit and never sent a configure.  The roundtrip also forces
	 * the wl_shm format events (queued when the server processed our
	 * bind) to be dispatched, so the format negotiation below sees the
	 * compositor's real advertisement instead of an empty list. */
	wl_display_roundtrip(h->dpy);
	pick_shm_format(h);

	h->running = true;

	return h;
}