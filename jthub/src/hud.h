/* hud.h - display, buffer, and scheduler internals (private) */
#ifndef HUD_H
#define HUD_H

#include "core.h"
#include <wayland-client.h>
#include "build/wlr-layer-shell-client-protocol.h"

struct Buffer {
	struct wl_buffer *wl;
	void  *data;
	int    w, h, stride;
	bool   busy;
};

typedef struct HUD {
	/* wayland globals */
	struct wl_display            *dpy;
	struct wl_registry           *reg;
	struct wl_compositor         *compositor;
	struct wl_shm                *shm;
	struct zwlr_layer_shell_v1    *shell;

/* surface / layer */
	struct wl_surface            *surface;
	struct zwlr_layer_surface_v1 *layer;

	/* shm format negotiated with the compositor */
	uint32_t   shm_fmt;
	uint32_t   formats[16];
	int        nformats;

	/* geometry (set by first configure, updated on resize) */
	int width, height;

	/* double-buffered render target */
	struct Buffer bufs[2];
	int           cur;       /* index of the buffer currently committed */
	bool          pending;   /* a redraw is waiting on a free buffer */

	/* canvas: the authoritative scene, ARGB32, width*height*4 bytes.
	 * Dirty regions are re-rasterized here, then blitted into whichever
	 * wl_buffer is next to commit.  It is never aliased to a wl_buffer,
	 * so it survives buffer swaps losslessly. */
	cairo_surface_t *cbuf;
	cairo_t         *cr;

	/* modules */
	size_t         nmod;
	Module       **mod;       /* ['nmod'] live module instances */
	bool           ready;     /* true after first configure + buffers */

	/* lifecycle */
	bool           running;
} HUD;

HUD *hud_new(HUD *h);
int  hud_run(HUD *h);
void hud_stop(HUD *h);
void hud_init_modules(HUD *h);
void hud_layout(HUD *h);
void hud_render(HUD *h);
void buffer_destroy(struct Buffer *b);

#endif