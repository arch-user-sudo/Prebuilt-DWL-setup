#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <linux/input-event-codes.h>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <wayland-client.h>
#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/props.h>
#include <spa/pod/builder.h>
#include <spa/pod/pod.h>

#include "config.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "dwl-layout-v1-client-protocol.h"

/* ---- globals ---- */
static struct wl_display *g_display;
static struct wl_registry *g_registry;
static struct wl_compositor *g_compositor;
static struct wl_shm *g_shm;
static struct wl_seat *g_seat;
static struct zwlr_layer_shell_v1 *g_layer_shell;
static struct xdg_wm_base *g_xdg_wm_base;
static struct wp_cursor_shape_manager_v1 *g_cursor_shape_mgr;

/* ---- ext-workspace-v1 client state ---- */
struct workspace;
struct workspace_group {
    struct wl_list link;
    struct ext_workspace_group_handle_v1 *handle;
};

struct workspace {
    struct wl_list link;
    struct ext_workspace_handle_v1 *handle;
    struct workspace_group *group;
    char *name;
    uint32_t state;
};

static struct wl_list g_workspace_groups = { &g_workspace_groups, &g_workspace_groups };
static struct wl_list g_workspaces = { &g_workspaces, &g_workspaces };
static struct ext_workspace_manager_v1 *g_workspace_mgr;

/* ---- dwl-layout-v1 client state ---- */
static struct dwl_layout_manager_v1 *g_layout_mgr;
static char g_layout_symbol[32];

static int g_epoll_fd = -1;
static int g_wl_fd;
static int g_timer_fd = -1;
static int g_render_timer_fd = -1;
static volatile sig_atomic_t g_running = 1;

/* PipeWire globals (no fd needed — pw_thread_loop runs its own thread) */

/* ---- output / scale tracking ---- */
struct output_state {
    struct wl_output *output;
    uint32_t name;
    int scale;
};

#define MAX_OUTPUTS 8
static struct output_state g_outputs[MAX_OUTPUTS];
static int g_n_outputs = 0;
static int g_max_scale = 1;

/* ---- pointer state ---- */
struct pointer_state {
    struct wl_pointer *pointer;
    struct wp_cursor_shape_device_v1 *cursor_shape;
    double x, y;
    uint32_t enter_serial;
    int on_bar;
    int dragging;
    int drag_region;
    struct item_def *hover_item;
    struct workspace *hover_ws;
};

static struct pointer_state g_pointer = { 0 };

/* ---- hit regions for click testing ---- */

struct hit_region {
    double x_min;
    double x_max;
    struct item_def *item;
    struct workspace *ws;
    int is_slider;
    double slider_x_min;
    double slider_x_max;
};

#define MAX_HIT_REGIONS 64
static struct hit_region g_hit_regions[MAX_HIT_REGIONS];
static int g_n_hit_regions = 0;

/* ---- bar state ---- */
struct bar {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;

    int width;
    int height;
    int scale;
    int configured;
    _Atomic int needs_render;

    struct {
        int fd;
        size_t size;
        void *data;
        struct wl_shm_pool *wl_pool;
    } pool;

    uint8_t *buf_data;
    struct wl_buffer *buffer;

    struct wl_callback *frame_cb;
    int frame_pending;

    cairo_surface_t *cairo;
    cairo_t *cr;
    PangoLayout *layout;
};

static struct bar g_bar = { 0 };

/* ---- SHM helpers ---- */
static int
create_anon_shm(size_t size)
{
    for (int i = 0; i < 100; i++) {
        char name[64];
        snprintf(name, sizeof(name), "/jtlnb-%d-%d", getpid(), i);
        int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            shm_unlink(name);
            if (ftruncate(fd, size) == 0)
                return fd;
            close(fd);
        }
    }
    return -1;
}

static void
pool_init(struct bar *b, size_t size)
{
    if (b->pool.fd >= 0) {
        if (b->buffer) { wl_buffer_destroy(b->buffer); b->buffer = NULL; }
        munmap(b->pool.data, b->pool.size);
        close(b->pool.fd);
        if (b->pool.wl_pool) wl_shm_pool_destroy(b->pool.wl_pool);
    }
    b->pool.fd = create_anon_shm(size);
    b->pool.size = size;
    b->pool.data = MAP_FAILED;
    b->pool.wl_pool = NULL;
    if (b->pool.fd < 0) return;
    b->pool.data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, b->pool.fd, 0);
    if (b->pool.data == MAP_FAILED) { close(b->pool.fd); b->pool.fd = -1; return; }
    b->pool.wl_pool = wl_shm_create_pool(g_shm, b->pool.fd, size);
}

static struct wl_buffer *
pool_create_buffer(struct bar *b, size_t offset, int w, int h, int stride, uint32_t fmt)
{
    if (!b->pool.wl_pool) return NULL;
    return wl_shm_pool_create_buffer(b->pool.wl_pool, offset, w, h, stride, fmt);
}

/* ---- module output ---- */
struct module_result {
    char *text;
};

/* ---- PipeWire backend (ported from JTLab) ---- */
#define PW_MAX_DEVICES 32

struct audio_dev {
    uint32_t id;
    struct pw_proxy *proxy;
    struct spa_hook node_listener;
    struct spa_hook proxy_listener;
    float volume;
    int muted;
    int channels;
    int is_sink;
    char name[128];
    char desc[160];
};

static struct {
    struct pw_thread_loop *thread_loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_registry *registry;
    struct spa_hook registry_listener;
    struct pw_metadata *metadata;
    struct spa_hook metadata_listener;
    struct audio_dev devices[PW_MAX_DEVICES];
    _Atomic int n_devices;
    _Atomic int n_sinks, n_sources;
    int sink_idx;
    int source_idx;
    char default_sink_json[512];
    char default_source_json[512];
    _Atomic int default_sink_valid;
    _Atomic int default_source_valid;
    struct spa_hook core_listener;
    _Atomic int connected;
    _Atomic int core_dead;
    _Atomic int pw_inited;
    int loop_started;
    int64_t retry_at_ms;
    int retry_delay_ms;
} g_pw = { 0 };

static void node_event_param(void *data, int seq, uint32_t id, uint32_t index,
                             uint32_t next, const struct spa_pod *param);
static const struct pw_node_events node_events = {
    .version = PW_VERSION_NODE_EVENTS,
    .param = node_event_param,
};

static const struct pw_proxy_events node_proxy_events = {
    .version = PW_VERSION_PROXY_EVENTS,
};

static int
metadata_event_property(void *data, uint32_t subject, const char *key,
                        const char *type, const char *value)
{
    (void)data; (void)subject; (void)type;
    if (!key || !value) return 0;
    if (strcmp(key, "default.audio.sink") == 0) {
        snprintf(g_pw.default_sink_json, sizeof(g_pw.default_sink_json), "%s", value);
        g_pw.default_sink_valid = 1;
        g_bar.needs_render = 1;
    } else if (strcmp(key, "default.audio.source") == 0) {
        snprintf(g_pw.default_source_json, sizeof(g_pw.default_source_json), "%s", value);
        g_pw.default_source_valid = 1;
        g_bar.needs_render = 1;
    }
    return 0;
}

static const struct pw_metadata_events metadata_events = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = metadata_event_property,
};

static int64_t
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
core_event_error(void *data, uint32_t id, int seq, int res, const char *message)
{
    (void)data; (void)id; (void)seq; (void)res; (void)message;
    g_pw.core_dead = 1;
    g_bar.needs_render = 1;
}

static const struct pw_core_events core_events = {
    .version = PW_VERSION_CORE_EVENTS,
    .error = core_event_error,
};

static void
registry_event_global(void *data, uint32_t id, uint32_t permissions,
                      const char *type, uint32_t version,
                      const struct spa_dict *props)
{
    (void)data; (void)permissions;

    if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
        if (!props) return;
        const char *mc = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
        if (!mc) return;
        int is_sink;
        if (strcmp(mc, "Audio/Sink") == 0) is_sink = 1;
        else if (strcmp(mc, "Audio/Source") == 0) is_sink = 0;
        else return;

        if (g_pw.n_devices >= PW_MAX_DEVICES) return;
        struct audio_dev *d = &g_pw.devices[g_pw.n_devices];
        memset(d, 0, sizeof(*d));
        d->id = id;
        d->is_sink = is_sink;

        const char *node_name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
        const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
        if (!desc) desc = spa_dict_lookup(props, PW_KEY_NODE_NICK);
        if (node_name)
            snprintf(d->name, sizeof(d->name), "%s", node_name);
        else if (desc)
            snprintf(d->name, sizeof(d->name), "%s", desc);
        else
            snprintf(d->name, sizeof(d->name), "node-%u", id);
        char tdesc[160];
        if (desc)
            snprintf(tdesc, sizeof(tdesc), "%s", desc);
        else
            snprintf(tdesc, sizeof(tdesc), "%s", d->name);
        snprintf(d->desc, sizeof(d->desc), "%s", tdesc);

        d->proxy = pw_registry_bind(g_pw.registry, id, type,
                                    version < PW_VERSION_NODE ? version : PW_VERSION_NODE, 0);
        if (d->proxy) {
            spa_zero(d->node_listener);
            spa_zero(d->proxy_listener);
            pw_proxy_add_object_listener(d->proxy, &d->node_listener,
                                         &node_events, d);
            pw_proxy_add_listener(d->proxy, &d->proxy_listener,
                                  &node_proxy_events, d);
            uint32_t ids[] = { SPA_PARAM_Props };
            pw_node_subscribe_params((struct pw_node *)d->proxy, ids, 1);
        }
        g_pw.n_devices++;
        if (is_sink) g_pw.n_sinks++;
        else g_pw.n_sources++;
        g_bar.needs_render = 1;
        return;
    }

    if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
        if (!props) return;
        const char *mn = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
        if (!mn || strcmp(mn, "default") != 0) return;
        if (g_pw.metadata) return;
        g_pw.metadata = (struct pw_metadata *)pw_registry_bind(
            g_pw.registry, id, type,
            version < PW_VERSION_METADATA ? version : PW_VERSION_METADATA, 0);
        if (g_pw.metadata) {
            spa_zero(g_pw.metadata_listener);
            pw_metadata_add_listener(g_pw.metadata, &g_pw.metadata_listener,
                                     &metadata_events, NULL);
        }
        return;
    }
}

static void
registry_event_global_remove(void *data, uint32_t id)
{
    (void)data;
    for (int i = 0; i < g_pw.n_devices; i++) {
        if (g_pw.devices[i].id != id) continue;
        struct audio_dev *d = &g_pw.devices[i];
        int n_after = g_pw.n_devices - i - 1;

        if (d->proxy) {
            spa_hook_remove(&d->node_listener);
            spa_hook_remove(&d->proxy_listener);
            pw_proxy_destroy(d->proxy);
            d->proxy = NULL;
        }
        if (d->is_sink) g_pw.n_sinks--;
        else g_pw.n_sources--;
        if (g_pw.sink_idx == i) g_pw.sink_idx = -1;
        else if (g_pw.sink_idx > i) g_pw.sink_idx--;
        if (g_pw.source_idx == i) g_pw.source_idx = -1;
        else if (g_pw.source_idx > i) g_pw.source_idx--;

        if (n_after > 0) {
            for (int k = i + 1; k < g_pw.n_devices; k++) {
                struct audio_dev *s = &g_pw.devices[k];
                if (s->proxy) {
                    spa_hook_remove(&s->node_listener);
                    spa_hook_remove(&s->proxy_listener);
                }
            }
        }

        memmove(&g_pw.devices[i], &g_pw.devices[i + 1],
                (size_t)n_after * sizeof(struct audio_dev));
        g_pw.n_devices--;

        for (int k = i; k < g_pw.n_devices; k++) {
            struct audio_dev *s = &g_pw.devices[k];
            if (s->proxy) {
                pw_proxy_add_object_listener(s->proxy, &s->node_listener,
                                             &node_events, s);
                pw_proxy_add_listener(s->proxy, &s->proxy_listener,
                                      &node_proxy_events, s);
            }
        }
        g_bar.needs_render = 1;
        return;
    }
}

static const struct pw_registry_events registry_events = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = registry_event_global,
    .global_remove = registry_event_global_remove,
};

static void
node_event_param(void *data, int seq, uint32_t id, uint32_t index,
                 uint32_t next, const struct spa_pod *param)
{
    (void)seq; (void)index; (void)next;

    struct audio_dev *d = data;
    if (!d) return;
    if (id != SPA_PARAM_Props || !param) return;
    if (param->type != SPA_TYPE_Object) return;

    const struct spa_pod_object *obj = (const struct spa_pod_object *)param;
    if (obj->body.type != SPA_TYPE_OBJECT_Props) return;
    if (param->size <= sizeof(struct spa_pod_object_body)) return;

    const uint8_t *body = (const uint8_t *)&obj->body + sizeof(struct spa_pod_object_body);
    uint32_t body_size = (uint32_t)(param->size - sizeof(struct spa_pod_object_body));

    float volumes[64];
    int n_ch = 0;
    int muted = -1;

    /* Iterate properties: each is { key:u32, flags:u32, value:pod... } */
    uint32_t off = 0;
    while (off + 8 <= body_size) {
        const struct spa_pod_prop *prop = (const struct spa_pod_prop *)(body + off);
        uint32_t padded = (uint32_t)SPA_ROUND_UP_N(SPA_POD_PROP_SIZE(prop), 8);
        if (padded == 0 || off + padded > body_size) break;

        if (prop->key == SPA_PROP_channelVolumes && prop->value.type == SPA_TYPE_Array) {
            const struct spa_pod_array_body *arr =
                (const struct spa_pod_array_body *)SPA_POD_BODY(&prop->value);
            uint32_t child_size = arr->child.size;
            if (child_size == sizeof(float)) {
                const void *data_ptr = (const uint8_t *)arr + sizeof(*arr);
                uint32_t data_size = (uint32_t)(SPA_POD_BODY_SIZE(&prop->value) - sizeof(*arr));
                n_ch = (int)(data_size / child_size);
                if (n_ch > 64) n_ch = 64;
                const float *vol_data = data_ptr;
                for (int i = 0; i < n_ch; i++)
                    volumes[i] = vol_data[i];
            }
        } else if (prop->key == SPA_PROP_mute && prop->value.type == SPA_TYPE_Bool) {
            muted = *(const uint32_t *)SPA_POD_BODY(&prop->value) ? 1 : 0;
        }
        off += padded;
    }

    if (n_ch > 0) {
        float sum = 0;
        for (int i = 0; i < n_ch; i++) sum += volumes[i];
        d->volume = cbrtf(sum / (float)n_ch) * 100.0f;
        d->channels = n_ch;
    }
    if (muted >= 0) d->muted = muted;
    g_bar.needs_render = 1;
}

static void
extract_json_name(const char *json, char *out, size_t outsz)
{
    out[0] = '\0';
    if (!json) return;
    const char *p = strstr(json, "\"name\"");
    if (!p) { snprintf(out, outsz, "%s", json); return; }
    const char *q = strchr(p + 6, ':');
    if (!q) return;
    q++;
    while (*q == ' ' || *q == '\t') q++;
    if (*q != '"') { snprintf(out, outsz, "%s", json); return; }
    q++;
    size_t n = 0;
    while (*q && *q != '"' && n + 1 < outsz) out[n++] = *q++;
    out[n] = '\0';
}

/* Caller must hold the PipeWire thread-loop lock. */
static int
pw_pick_sink_locked(void)
{
    char default_sink[256];
    if (g_pw.default_sink_valid)
        extract_json_name(g_pw.default_sink_json, default_sink, sizeof(default_sink));
    else
        default_sink[0] = '\0';

    int best = -1;
    for (int i = 0; i < g_pw.n_devices; i++) {
        struct audio_dev *d = &g_pw.devices[i];
        if (!d->is_sink) continue;
        if (default_sink[0] && strcmp(default_sink, d->name) == 0) {
            best = i;
            break;
        }
        if (best < 0) best = i;
    }
    g_pw.sink_idx = best;
    return best;
}

/* Snapshot of the current default sink, for use by the bar (main thread). */
static void
pw_snapshot(float *volume, int *muted, int *has_value)
{
    *volume = 0.0f;
    *muted = 0;
    *has_value = 0;
    if (!g_pw.thread_loop) return;

    pw_thread_loop_lock(g_pw.thread_loop);
    /* While the connection is down, report no value instead of stale
     * device state left over from before the disconnect. */
    if (!g_pw.connected || g_pw.core_dead) {
        pw_thread_loop_unlock(g_pw.thread_loop);
        return;
    }
    int idx = pw_pick_sink_locked();
    if (idx >= 0 && idx < g_pw.n_devices) {
        struct audio_dev *d = &g_pw.devices[idx];
        *volume = d->volume;
        *muted = d->muted;
        *has_value = 1;
    }
    pw_thread_loop_unlock(g_pw.thread_loop);
}

static void
pw_drop_core(void)
{
    if (g_pw.registry) {
        spa_hook_remove(&g_pw.registry_listener);
        pw_proxy_destroy((struct pw_proxy *)g_pw.registry);
        g_pw.registry = NULL;
    }
    if (g_pw.core) {
        spa_hook_remove(&g_pw.core_listener);
        pw_core_disconnect(g_pw.core);
        g_pw.core = NULL;
    }
}

static void
pw_connect(void)
{
    if (g_pw.connected && !g_pw.core_dead) return;

    if (!g_pw.thread_loop) {
        if (!g_pw.pw_inited) {
            pw_init(NULL, NULL);
            g_pw.pw_inited = 1;
        }
        g_pw.thread_loop = pw_thread_loop_new("jtlnb", NULL);
        if (!g_pw.thread_loop) return;

        g_pw.context = pw_context_new(pw_thread_loop_get_loop(g_pw.thread_loop),
                                      NULL, 0);
        if (!g_pw.context) {
            pw_thread_loop_destroy(g_pw.thread_loop);
            g_pw.thread_loop = NULL;
            return;
        }
        if (pw_thread_loop_start(g_pw.thread_loop) != 0) {
            pw_context_destroy(g_pw.context);
            pw_thread_loop_destroy(g_pw.thread_loop);
            g_pw.thread_loop = NULL;
            g_pw.context = NULL;
            return;
        }
        g_pw.loop_started = 1;
    }

    pw_thread_loop_lock(g_pw.thread_loop);

    g_pw.connected = 0;

    g_pw.core = pw_context_connect(g_pw.context, NULL, 0);
    if (g_pw.core) {
        spa_zero(g_pw.core_listener);
        pw_core_add_listener(g_pw.core, &g_pw.core_listener, &core_events, NULL);
        g_pw.core_dead = 0;

        g_pw.registry = pw_core_get_registry(g_pw.core, PW_VERSION_REGISTRY, 0);
        if (g_pw.registry) {
            spa_zero(g_pw.registry_listener);
            pw_registry_add_listener(g_pw.registry, &g_pw.registry_listener,
                                     &registry_events, NULL);
            g_pw.connected = 1;
            g_pw.retry_delay_ms = 250;
        }
    }

    if (!g_pw.connected)
        pw_drop_core();

    pw_thread_loop_unlock(g_pw.thread_loop);
}

static void
pw_disconnect(void)
{
    if (!g_pw.thread_loop) return;

    pw_thread_loop_lock(g_pw.thread_loop);

    for (int i = 0; i < g_pw.n_devices; i++) {
        struct audio_dev *d = &g_pw.devices[i];
        if (d->proxy) {
            spa_hook_remove(&d->node_listener);
            spa_hook_remove(&d->proxy_listener);
            pw_proxy_destroy(d->proxy);
            d->proxy = NULL;
        }
    }
    g_pw.n_devices = 0;
    g_pw.n_sinks = 0;
    g_pw.n_sources = 0;
    g_pw.sink_idx = -1;
    g_pw.source_idx = -1;

    if (g_pw.metadata) {
        spa_hook_remove(&g_pw.metadata_listener);
        pw_proxy_destroy((struct pw_proxy *)g_pw.metadata);
        g_pw.metadata = NULL;
    }
    pw_drop_core();

    g_pw.default_sink_valid = 0;
    g_pw.default_source_valid = 0;
    g_pw.connected = 0;
    g_pw.core_dead = 0;

    pw_thread_loop_unlock(g_pw.thread_loop);
}

static void
pw_reconnect_check(void)
{
    if (g_pw.connected && !g_pw.core_dead) return;

    int64_t now = now_ms();
    if (now < g_pw.retry_at_ms) return;

    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0]) {
        char path[512];
        snprintf(path, sizeof(path), "%s/pipewire-0", rt);
        if (access(path, F_OK) != 0) {
            g_pw.retry_at_ms = now + 1000;
            return;
        }
    }

    if (g_pw.thread_loop)
        pw_disconnect();

    g_pw.retry_at_ms = now + g_pw.retry_delay_ms;
    g_pw.retry_delay_ms *= 2;
    if (g_pw.retry_delay_ms > 5000) g_pw.retry_delay_ms = 5000;
    pw_connect();
}

static void
pw_shutdown(void)
{
    if (g_pw.thread_loop) {
        if (g_pw.loop_started)
            pw_thread_loop_stop(g_pw.thread_loop);

        pw_disconnect();

        pw_context_destroy(g_pw.context);
        g_pw.context = NULL;
        pw_thread_loop_destroy(g_pw.thread_loop);
        g_pw.thread_loop = NULL;
        g_pw.loop_started = 0;
    }

    if (g_pw.pw_inited) {
        pw_deinit();
        g_pw.pw_inited = 0;
    }
}

static void
pw_set_volume(float vol_pct)
{
    if (!g_pw.thread_loop) return;

    float linear = powf(vol_pct / 100.0f, 3.0f);
    if (linear < 0.0f) linear = 0.0f;
    if (linear > 1.0f) linear = 1.0f;

    pw_thread_loop_lock(g_pw.thread_loop);
    int idx = pw_pick_sink_locked();
    struct audio_dev *d = (idx >= 0 && idx < g_pw.n_devices) ? &g_pw.devices[idx] : NULL;
    if (!d || !d->proxy || d->channels == 0) {
        pw_thread_loop_unlock(g_pw.thread_loop);
        return;
    }

    uint8_t buffer[1024];
    struct spa_pod_builder builder;
    spa_pod_builder_init(&builder, buffer, sizeof(buffer));
    struct spa_pod_frame frame;

    spa_pod_builder_push_object(&builder, &frame,
                                SPA_TYPE_OBJECT_Props, SPA_PARAM_Props);
    spa_pod_builder_prop(&builder, SPA_PROP_channelVolumes, 0);
    struct spa_pod_frame arr_frame;
    spa_pod_builder_push_array(&builder, &arr_frame);
    for (int i = 0; i < d->channels; i++)
        spa_pod_builder_float(&builder, linear);
    spa_pod_builder_pop(&builder, &arr_frame);
    spa_pod_builder_pop(&builder, &frame);

    const struct spa_pod *pod = spa_pod_builder_deref(&builder, 0);
    if (pod)
        pw_node_set_param((struct pw_node *)d->proxy,
                          SPA_PARAM_Props, 0, pod);
    pw_thread_loop_unlock(g_pw.thread_loop);
}

static void
pw_set_mute(int muted)
{
    if (!g_pw.thread_loop) return;

    pw_thread_loop_lock(g_pw.thread_loop);
    int idx = pw_pick_sink_locked();
    struct audio_dev *d = (idx >= 0 && idx < g_pw.n_devices) ? &g_pw.devices[idx] : NULL;
    if (!d || !d->proxy) {
        pw_thread_loop_unlock(g_pw.thread_loop);
        return;
    }

    uint8_t buffer[256];
    struct spa_pod_builder builder;
    spa_pod_builder_init(&builder, buffer, sizeof(buffer));
    struct spa_pod_frame frame;

    spa_pod_builder_push_object(&builder, &frame,
                                SPA_TYPE_OBJECT_Props, SPA_PARAM_Props);
    spa_pod_builder_prop(&builder, SPA_PROP_mute, 0);
    spa_pod_builder_bool(&builder, muted);
    spa_pod_builder_pop(&builder, &frame);

    const struct spa_pod *pod = spa_pod_builder_deref(&builder, 0);
    if (pod)
        pw_node_set_param((struct pw_node *)d->proxy,
                          SPA_PARAM_Props, 0, pod);
    pw_thread_loop_unlock(g_pw.thread_loop);
}


/* ---- ext-workspace-v1 listeners ---- */
static void
workspace_handle_id(void *data, struct ext_workspace_handle_v1 *handle,
                    const char *id)
{
    (void)data; (void)handle; (void)id;
}

static void
workspace_handle_name(void *data, struct ext_workspace_handle_v1 *handle,
                      const char *name)
{
    (void)handle;
    struct workspace *ws = data;
    char *copy = strdup(name ? name : "");
    if (!copy) return;
    free(ws->name);
    ws->name = copy;
    g_bar.needs_render = 1;
}

static void
workspace_handle_coordinates(void *data, struct ext_workspace_handle_v1 *handle,
                             struct wl_array *coordinates)
{
    (void)data; (void)handle; (void)coordinates;
}

static void
workspace_handle_state(void *data, struct ext_workspace_handle_v1 *handle,
                       uint32_t state)
{
    (void)handle;
    struct workspace *ws = data;
    ws->state = state;
    g_bar.needs_render = 1;
}

static void
workspace_handle_capabilities(void *data, struct ext_workspace_handle_v1 *handle,
                              uint32_t capabilities)
{
    (void)data; (void)handle; (void)capabilities;
}

static void
workspace_handle_removed(void *data, struct ext_workspace_handle_v1 *handle)
{
    struct workspace *ws = data;
    wl_list_remove(&ws->link);
    ext_workspace_handle_v1_destroy(handle);
    free(ws->name);
    free(ws);
    g_bar.needs_render = 1;
}

static const struct ext_workspace_handle_v1_listener workspace_listener = {
    .id = workspace_handle_id,
    .name = workspace_handle_name,
    .coordinates = workspace_handle_coordinates,
    .state = workspace_handle_state,
    .capabilities = workspace_handle_capabilities,
    .removed = workspace_handle_removed,
};

static void
workspace_group_handle_capabilities(void *data,
                                    struct ext_workspace_group_handle_v1 *handle,
                                    uint32_t capabilities)
{
    (void)data; (void)handle; (void)capabilities;
}

static void
workspace_group_handle_output_enter(void *data,
                                    struct ext_workspace_group_handle_v1 *handle,
                                    struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void
workspace_group_handle_output_leave(void *data,
                                    struct ext_workspace_group_handle_v1 *handle,
                                    struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void
workspace_group_handle_workspace_enter(void *data,
                                       struct ext_workspace_group_handle_v1 *handle,
                                       struct ext_workspace_handle_v1 *workspace)
{
    (void)data; (void)handle; (void)workspace;
}

static void
workspace_group_handle_workspace_leave(void *data,
                                       struct ext_workspace_group_handle_v1 *handle,
                                       struct ext_workspace_handle_v1 *workspace)
{
    (void)data; (void)handle; (void)workspace;
}

static void
workspace_group_handle_removed(void *data,
                               struct ext_workspace_group_handle_v1 *handle)
{
    struct workspace_group *group = data;
    wl_list_remove(&group->link);
    ext_workspace_group_handle_v1_destroy(handle);
    free(group);
}

static const struct ext_workspace_group_handle_v1_listener workspace_group_listener = {
    .capabilities = workspace_group_handle_capabilities,
    .output_enter = workspace_group_handle_output_enter,
    .output_leave = workspace_group_handle_output_leave,
    .workspace_enter = workspace_group_handle_workspace_enter,
    .workspace_leave = workspace_group_handle_workspace_leave,
    .removed = workspace_group_handle_removed,
};

static void
workspace_manager_handle_workspace_group(void *data,
                                         struct ext_workspace_manager_v1 *manager,
                                         struct ext_workspace_group_handle_v1 *handle)
{
    (void)data; (void)manager;
    struct workspace_group *group = calloc(1, sizeof(*group));
    if (!group) {
        ext_workspace_group_handle_v1_destroy(handle);
        return;
    }
    group->handle = handle;
    ext_workspace_group_handle_v1_add_listener(handle, &workspace_group_listener, group);
    wl_list_insert(g_workspace_groups.prev, &group->link);
}

static void
workspace_manager_handle_workspace(void *data,
                                   struct ext_workspace_manager_v1 *manager,
                                   struct ext_workspace_handle_v1 *handle)
{
    (void)data; (void)manager;
    struct workspace *ws = calloc(1, sizeof(*ws));
    if (!ws) {
        ext_workspace_handle_v1_destroy(handle);
        return;
    }
    ws->handle = handle;
    ext_workspace_handle_v1_add_listener(handle, &workspace_listener, ws);
    wl_list_insert(g_workspaces.prev, &ws->link);
}

static void
workspace_manager_handle_done(void *data, struct ext_workspace_manager_v1 *manager)
{
    (void)data; (void)manager;
    g_bar.needs_render = 1;
}

static void
workspace_manager_handle_finished(void *data,
                                  struct ext_workspace_manager_v1 *manager)
{
    (void)data;
    if (manager == g_workspace_mgr)
        g_workspace_mgr = NULL;
    ext_workspace_manager_v1_destroy(manager);
    g_bar.needs_render = 1;
}

static const struct ext_workspace_manager_v1_listener workspace_manager_listener = {
    .workspace_group = workspace_manager_handle_workspace_group,
    .workspace = workspace_manager_handle_workspace,
    .done = workspace_manager_handle_done,
    .finished = workspace_manager_handle_finished,
};

/* ---- dwl-layout-v1 listener ---- */
static void
layout_manager_handle_layout(void *data, struct dwl_layout_manager_v1 *manager,
                             const char *output, const char *symbol)
{
    (void)data; (void)manager; (void)output;
    snprintf(g_layout_symbol, sizeof(g_layout_symbol), "%s", symbol ? symbol : "");
    g_bar.needs_render = 1;
}

static const struct dwl_layout_manager_v1_listener layout_manager_listener = {
    .layout = layout_manager_handle_layout,
};

/* ---- wl_output listener for scale tracking ---- */
static void
output_handle_geometry(void *data, struct wl_output *output,
                       int32_t x, int32_t y, int32_t phys_w, int32_t phys_h,
                       int32_t subpixel, const char *make, const char *model, int32_t transform)
{
    (void)data; (void)output; (void)x; (void)y;
    (void)phys_w; (void)phys_h; (void)subpixel;
    (void)make; (void)model; (void)transform;
}

static void
output_handle_scale(void *data, struct wl_output *output, int32_t factor)
{
    (void)output;
    uint32_t name = (uint32_t)(uintptr_t)data;
    if (factor < 1) factor = 1;
    /* Update stored scale for this output and recalculate max */
    for (int i = 0; i < g_n_outputs; i++) {
        if (g_outputs[i].name == name) {
            g_outputs[i].scale = factor;
            break;
        }
    }
    g_max_scale = 1;
    for (int i = 0; i < g_n_outputs; i++) {
        if (g_outputs[i].scale > g_max_scale)
            g_max_scale = g_outputs[i].scale;
    }
    g_bar.needs_render = 1;
}

static void
output_handle_mode(void *data, struct wl_output *output,
                   uint32_t flags, int32_t width, int32_t height, int32_t refresh)
{
    (void)data; (void)output; (void)flags; (void)width; (void)height; (void)refresh;
}

static void
output_handle_done(void *data, struct wl_output *output)
{
    (void)data; (void)output;
}

static void
output_handle_name(void *data, struct wl_output *output, const char *name)
{
    (void)data; (void)output; (void)name;
}

static void
output_handle_description(void *data, struct wl_output *output, const char *description)
{
    (void)data; (void)output; (void)description;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_handle_geometry,
    .mode = output_handle_mode,
    .done = output_handle_done,
    .scale = output_handle_scale,
    .name = output_handle_name,
    .description = output_handle_description,
};

/* ---- Wayland listeners ---- */
static const struct zwlr_layer_surface_v1_listener layer_surface_listener;

static void
registry_global(void *data, struct wl_registry *reg, uint32_t name,
                const char *interface, uint32_t version)
{
    (void)data; (void)version;
    if (strcmp(interface, wl_compositor_interface.name) == 0)
        g_compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    else if (strcmp(interface, wl_shm_interface.name) == 0)
        g_shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    else if (strcmp(interface, wl_seat_interface.name) == 0)
        g_seat = wl_registry_bind(reg, name, &wl_seat_interface, 5);
    else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0)
        g_layer_shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, 3);
    else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        g_xdg_wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        g_cursor_shape_mgr = wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
        g_workspace_mgr = wl_registry_bind(reg, name, &ext_workspace_manager_v1_interface, 1);
        if (g_workspace_mgr)
            ext_workspace_manager_v1_add_listener(g_workspace_mgr, &workspace_manager_listener, NULL);
    } else if (strcmp(interface, dwl_layout_manager_v1_interface.name) == 0) {
        g_layout_mgr = wl_registry_bind(reg, name, &dwl_layout_manager_v1_interface, 1);
        if (g_layout_mgr)
            dwl_layout_manager_v1_add_listener(g_layout_mgr, &layout_manager_listener, NULL);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        struct wl_output *output = wl_registry_bind(reg, name, &wl_output_interface, 2);
        if (g_n_outputs < MAX_OUTPUTS) {
            g_outputs[g_n_outputs].output = output;
            g_outputs[g_n_outputs].name = name;
            g_outputs[g_n_outputs].scale = 1;
            g_n_outputs++;
        } else {
            wl_output_destroy(output);
        }
        wl_output_add_listener(output, &output_listener, (void *)(uintptr_t)name);
    }
}

static void
registry_global_remove(void *data, struct wl_registry *reg, uint32_t name)
{
    (void)reg;
    for (int i = 0; i < g_n_outputs; i++) {
        if (g_outputs[i].name == name) {
            wl_output_destroy(g_outputs[i].output);
            g_outputs[i] = g_outputs[--g_n_outputs];
            break;
        }
    }
    g_max_scale = 1;
    for (int i = 0; i < g_n_outputs; i++) {
        if (g_outputs[i].scale > g_max_scale)
            g_max_scale = g_outputs[i].scale;
    }
    (void)data;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void bar_render(struct bar *b);
static void render_timer_set(int enable);

static void
layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *surface,
                        uint32_t serial, uint32_t width, uint32_t height)
{
    (void)data;
    zwlr_layer_surface_v1_ack_configure(surface, serial);

    struct bar *b = &g_bar;
    int scale = g_max_scale > 0 ? g_max_scale : 1;
    int phys_w = width * scale;
    int phys_h = height * scale;
    int new_stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, phys_w);

    if ((int)width != b->width || (int)height != b->height || scale != b->scale || !b->buf_data) {
        if (b->cairo) { cairo_surface_destroy(b->cairo); b->cairo = NULL; }
        if (b->cr) { cairo_destroy(b->cr); b->cr = NULL; }
        if (b->layout) { g_object_unref(b->layout); b->layout = NULL; }

        b->width = width;
        b->height = height;
        b->scale = scale;
        size_t buf_size = new_stride * phys_h;
        pool_init(b, buf_size);
        if (b->pool.fd < 0 || b->pool.data == MAP_FAILED || !b->pool.wl_pool) {
            fprintf(stderr, "jtlnb: SHM allocation failed\n");
            b->configured = 0;
            return;
        }
        b->buf_data = b->pool.data;
        b->cairo = cairo_image_surface_create_for_data(
            b->pool.data, CAIRO_FORMAT_ARGB32, phys_w, phys_h, new_stride);
        b->cr = cairo_create(b->cairo);
        cairo_scale(b->cr, scale, scale);
        b->layout = pango_cairo_create_layout(b->cr);
    }
    b->configured = 1;
    bar_render(b);
    b->needs_render = 0;
}

static void
layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *surface)
{
    (void)data; (void)surface;
    g_running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

/* Frame callback → one buffer in flight at a time */
static void
bar_frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
    struct bar *b = data;
    (void)time;
    if (b->frame_cb == cb)
        b->frame_cb = NULL;
    wl_callback_destroy(cb);
    b->frame_pending = 0;
}

static const struct wl_callback_listener frame_listener = {
    .done = bar_frame_done,
};

/* XDG base listener */
static void
xdg_wm_base_ping_handler(void *data, struct xdg_wm_base *shell, uint32_t serial)
{
    (void)data;
    xdg_wm_base_pong(shell, serial);
}

static const struct xdg_wm_base_listener xdg_wm_base_listener = {
    .ping = xdg_wm_base_ping_handler,
};

/* ---- Click actions ---- */
static void
exec_cmd(const char *cmd)
{
    if (!cmd || !cmd[0]) return;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", cmd, NULL);
        _exit(127);
    }
}

static void
workspace_activate(struct workspace *ws)
{
    if (!ws || !ws->handle || !g_workspace_mgr) return;
    ext_workspace_handle_v1_activate(ws->handle);
    ext_workspace_manager_v1_commit(g_workspace_mgr);
}

/* ---- Hit-test and dispatch click ---- */
static void
dispatch_click(double px, double py)
{
    (void)py;
    for (int i = 0; i < g_n_hit_regions; i++) {
        struct hit_region *hr = &g_hit_regions[i];
        if (px >= hr->x_min && px < hr->x_max) {
            struct item_def *item = hr->item;
            if (hr->ws) {
                workspace_activate(hr->ws);
                return;
            }
            if (hr->is_slider && item->type == MOD_PIPEWIRE) {
                double range = hr->slider_x_max - hr->slider_x_min;
                float vol; int muted, has;
                pw_snapshot(&vol, &muted, &has);
                if (range > 0 && has) {
                    double pct = (px - hr->slider_x_min) / range * PW_VOLUME_MAX;
                    if (pct < PW_VOLUME_MIN) pct = PW_VOLUME_MIN;
                    if (pct > PW_VOLUME_MAX) pct = PW_VOLUME_MAX;
                    pw_set_volume(pct);
                    g_bar.needs_render = 1;
                }
                return;
            }
            if (item->on_click) {
                if (item->type == MOD_PIPEWIRE && strcmp(item->on_click, "toggle") == 0) {
                    float vol; int muted, has;
                    pw_snapshot(&vol, &muted, &has);
                    if (has) {
                        pw_set_mute(!muted);
                        g_bar.needs_render = 1;
                    }
                } else {
                    exec_cmd(item->on_click);
                }
            }
            return;
        }
    }
}

/* ---- Scroll actions ---- */
static void
dispatch_scroll_up(double px, double py)
{
    (void)py;
    for (int i = 0; i < g_n_hit_regions; i++) {
        struct hit_region *hr = &g_hit_regions[i];
        if (px >= hr->x_min && px < hr->x_max) {
            struct item_def *item = hr->item;
            if (item->type == MOD_PIPEWIRE) {
                float vol; int muted, has;
                pw_snapshot(&vol, &muted, &has);
                if (has) {
                    float new_vol = vol + PW_SCROLL_STEP;
                    if (new_vol > PW_VOLUME_MAX) new_vol = PW_VOLUME_MAX;
                    pw_set_volume(new_vol);
                    g_bar.needs_render = 1;
                }
            } else if (item->on_scroll_up) {
                exec_cmd(item->on_scroll_up);
            }
            return;
        }
    }
}

static void
dispatch_scroll_down(double px, double py)
{
    (void)py;
    for (int i = 0; i < g_n_hit_regions; i++) {
        struct hit_region *hr = &g_hit_regions[i];
        if (px >= hr->x_min && px < hr->x_max) {
            struct item_def *item = hr->item;
            if (item->type == MOD_PIPEWIRE) {
                float vol; int muted, has;
                pw_snapshot(&vol, &muted, &has);
                if (has) {
                    float new_vol = vol - PW_SCROLL_STEP;
                    if (new_vol < PW_VOLUME_MIN) new_vol = PW_VOLUME_MIN;
                    pw_set_volume(new_vol);
                    g_bar.needs_render = 1;
                }
            } else if (item->on_scroll_down) {
                exec_cmd(item->on_scroll_down);
            }
            return;
        }
    }
}

static void
dispatch_scroll_click(double px, double py)
{
    (void)py;
    for (int i = 0; i < g_n_hit_regions; i++) {
        struct hit_region *hr = &g_hit_regions[i];
        if (px >= hr->x_min && px < hr->x_max) {
            struct item_def *item = hr->item;
            if (item->type == MOD_PIPEWIRE) {
                float vol; int muted, has;
                pw_snapshot(&vol, &muted, &has);
                if (has) {
                    pw_set_mute(!muted);
                    g_bar.needs_render = 1;
                }
            }
            return;
        }
    }
}

/* ---- wl_pointer listeners ---- */
static void
pointer_handle_enter(void *data, struct wl_pointer *pointer,
                     uint32_t serial, struct wl_surface *surface,
                     wl_fixed_t sx, wl_fixed_t sy)
{
    (void)data; (void)pointer;
    g_pointer.enter_serial = serial;
    g_pointer.x = wl_fixed_to_double(sx);
    g_pointer.y = wl_fixed_to_double(sy);
    g_pointer.on_bar = (surface == g_bar.surface);

    if (g_pointer.cursor_shape)
        wp_cursor_shape_device_v1_set_shape(g_pointer.cursor_shape, serial,
                                            WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void
pointer_handle_leave(void *data, struct wl_pointer *pointer,
                     uint32_t serial, struct wl_surface *surface)
{
    (void)data; (void)pointer; (void)serial;
    if (surface == g_bar.surface) {
        g_pointer.on_bar = 0;
        g_pointer.dragging = 0;
        render_timer_set(0);
        g_pointer.hover_item = NULL;
        g_pointer.hover_ws = NULL;
        g_bar.needs_render = 1;
    }
}

static void
pointer_handle_motion(void *data, struct wl_pointer *pointer,
                      uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)data; (void)pointer; (void)time;
    g_pointer.x = wl_fixed_to_double(sx);
    g_pointer.y = wl_fixed_to_double(sy);

    if (!g_pointer.on_bar) return;

    /* Handle slider drag */
    if (g_pointer.dragging) {
        struct hit_region *hr = &g_hit_regions[g_pointer.drag_region];
        double range = hr->slider_x_max - hr->slider_x_min;
        float vol; int muted, has;
        pw_snapshot(&vol, &muted, &has);
        if (range > 0 && has) {
            double pct = (g_pointer.x - hr->slider_x_min) / range * PW_VOLUME_MAX;
            if (pct < PW_VOLUME_MIN) pct = PW_VOLUME_MIN;
            if (pct > PW_VOLUME_MAX) pct = PW_VOLUME_MAX;
            pw_set_volume(pct);
            g_bar.needs_render = 1;
        }
        return;
    }

    /* Update hover state — only match bar items when cursor is in the bar area */
    struct item_def *new_hover = NULL;
    struct workspace *new_hover_ws = NULL;
    if (g_pointer.y < BAR_HEIGHT) {
        for (int i = 0; i < g_n_hit_regions; i++) {
            struct hit_region *hr = &g_hit_regions[i];
            if (g_pointer.x >= hr->x_min && g_pointer.x < hr->x_max) {
                new_hover = hr->item;
                new_hover_ws = hr->ws;
                break;
            }
        }
    }

    if (new_hover != g_pointer.hover_item || new_hover_ws != g_pointer.hover_ws) {
        g_pointer.hover_item = new_hover;
        g_pointer.hover_ws = new_hover_ws;
        g_bar.needs_render = 1;
    }
}

static void
pointer_handle_button(void *data, struct wl_pointer *pointer,
                      uint32_t serial, uint32_t time, uint32_t button,
                      uint32_t state)
{
    (void)data; (void)pointer; (void)serial; (void)time;

    if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (!g_pointer.on_bar) return;

        for (int i = 0; i < g_n_hit_regions; i++) {
            struct hit_region *hr = &g_hit_regions[i];
            if (g_pointer.x >= hr->x_min && g_pointer.x < hr->x_max) {
                if (hr->is_slider && hr->item->type == MOD_PIPEWIRE) {
                    double range = hr->slider_x_max - hr->slider_x_min;
                    float vol; int muted, has;
                    pw_snapshot(&vol, &muted, &has);
                    if (range <= 0 || !has) return;
                    g_pointer.dragging = 1;
                    g_pointer.drag_region = i;
                    render_timer_set(1);
                    double pct = (g_pointer.x - hr->slider_x_min) / range * PW_VOLUME_MAX;
                    if (pct < PW_VOLUME_MIN) pct = PW_VOLUME_MIN;
                    if (pct > PW_VOLUME_MAX) pct = PW_VOLUME_MAX;
                    pw_set_volume(pct);
                    g_bar.needs_render = 1;
                    return;
                }
                break;
            }
        }
        dispatch_click(g_pointer.x, g_pointer.y);
    } else if (button == BTN_LEFT && state != WL_POINTER_BUTTON_STATE_PRESSED) {
        g_pointer.dragging = 0;
        render_timer_set(0);
    } else if (button == BTN_MIDDLE && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (!g_pointer.on_bar) return;
        dispatch_scroll_click(g_pointer.x, g_pointer.y);
    }
}

static void
pointer_handle_axis(void *data, struct wl_pointer *pointer,
                    uint32_t time, uint32_t axis,
                    wl_fixed_t value)
{
    (void)data; (void)pointer; (void)time;
    if (!g_pointer.on_bar) return;
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;

    double v = wl_fixed_to_double(value);
    if (v < 0)
        dispatch_scroll_up(g_pointer.x, g_pointer.y);
    else if (v > 0)
        dispatch_scroll_down(g_pointer.x, g_pointer.y);
}

static void
pointer_handle_axis_stop(void *data, struct wl_pointer *pointer,
                         uint32_t time, uint32_t axis)
{
    (void)data; (void)pointer; (void)time; (void)axis;
}

static void
pointer_handle_axis_discrete(void *data, struct wl_pointer *pointer,
                             uint32_t axis, int32_t discrete)
{
    (void)data; (void)pointer; (void)axis; (void)discrete;
}

static void
pointer_handle_frame(void *data, struct wl_pointer *pointer)
{
    (void)data; (void)pointer;
}

static void
pointer_handle_axis_source(void *data, struct wl_pointer *pointer,
                           uint32_t source)
{
    (void)data; (void)pointer; (void)source;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_handle_enter,
    .leave = pointer_handle_leave,
    .motion = pointer_handle_motion,
    .button = pointer_handle_button,
    .axis = pointer_handle_axis,
    .frame = pointer_handle_frame,
    .axis_source = pointer_handle_axis_source,
    .axis_stop = pointer_handle_axis_stop,
    .axis_discrete = pointer_handle_axis_discrete,
};

/* ---- Seat listener ---- */
static void
seat_handle_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
    (void)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !g_pointer.pointer) {
        g_pointer.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(g_pointer.pointer, &pointer_listener, NULL);
        if (g_cursor_shape_mgr)
            g_pointer.cursor_shape = wp_cursor_shape_manager_v1_get_pointer(g_cursor_shape_mgr, g_pointer.pointer);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && g_pointer.pointer) {
        if (g_pointer.cursor_shape) {
            wp_cursor_shape_device_v1_destroy(g_pointer.cursor_shape);
            g_pointer.cursor_shape = NULL;
        }
        wl_pointer_destroy(g_pointer.pointer);
        g_pointer.pointer = NULL;
    }
}

static void
seat_handle_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_handle_capabilities,
    .name = seat_handle_name,
};

/* Signal handler */
static void
handle_signal(int sig) { (void)sig; g_running = 0; }

static void
install_signal_handlers(void)
{
    struct sigaction sa = { .sa_handler = handle_signal, .sa_flags = SA_RESTART };
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct sigaction sa_ign = { .sa_handler = SIG_IGN };
    sigemptyset(&sa_ign.sa_mask);
    sigaction(SIGCHLD, &sa_ign, NULL);
}

/* ---- Setup/Cleanup ---- */
static int
wayland_setup(void)
{
    g_display = wl_display_connect(NULL);
    if (!g_display) { fprintf(stderr, "jtlnb: cannot connect to wayland display\n"); return 0; }

    g_registry = wl_display_get_registry(g_display);
    wl_registry_add_listener(g_registry, &registry_listener, NULL);
    wl_display_roundtrip(g_display);

    if (!g_compositor || !g_shm || !g_layer_shell) {
        fprintf(stderr, "jtlnb: missing wayland globals\n");
        wl_display_disconnect(g_display);
        return 0;
    }

    if (g_xdg_wm_base)
        xdg_wm_base_add_listener(g_xdg_wm_base, &xdg_wm_base_listener, NULL);
    if (g_seat)
        wl_seat_add_listener(g_seat, &seat_listener, NULL);

    struct wl_surface *surf = wl_compositor_create_surface(g_compositor);
    g_bar.surface = surf;

    struct zwlr_layer_surface_v1 *ls =
        zwlr_layer_shell_v1_get_layer_surface(g_layer_shell, surf, NULL, BAR_LAYER, "jtlnb");
    g_bar.layer_surface = ls;
    zwlr_layer_surface_v1_add_listener(ls, &layer_surface_listener, NULL);

    uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                      ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
#if BAR_ANCHOR_TOP
    anchor |= ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP;
#else
    anchor |= ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
#endif

    zwlr_layer_surface_v1_set_anchor(ls, anchor);
    zwlr_layer_surface_v1_set_size(ls, 0, BAR_HEIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(ls, BAR_HEIGHT);
    zwlr_layer_surface_v1_set_keyboard_interactivity(ls, 0);
    wl_surface_commit(surf);
    return 1;
}

static int
event_loop_setup(void)
{
    g_epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (g_epoll_fd < 0) { fprintf(stderr, "jtlnb: epoll_create1 failed\n"); return 0; }

    g_wl_fd = wl_display_get_fd(g_display);
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = g_wl_fd };
    if (epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, g_wl_fd, &ev) < 0) {
        fprintf(stderr, "jtlnb: epoll_ctl failed\n"); close(g_epoll_fd); return 0;
    }

    g_timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (g_timer_fd >= 0) {
        struct itimerspec its = {
            .it_interval = { .tv_sec = (time_t)CLOCK_INTERVAL,
                             .tv_nsec = (long)((CLOCK_INTERVAL - (time_t)CLOCK_INTERVAL) * 1e9) },
            .it_value = { .tv_sec = (time_t)CLOCK_INTERVAL,
                          .tv_nsec = (long)((CLOCK_INTERVAL - (time_t)CLOCK_INTERVAL) * 1e9) }
        };
        timerfd_settime(g_timer_fd, 0, &its, NULL);
        ev = (struct epoll_event){ .events = EPOLLIN, .data.fd = g_timer_fd };
        epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, g_timer_fd, &ev);
    }

    g_render_timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (g_render_timer_fd >= 0) {
        ev = (struct epoll_event){ .events = EPOLLIN, .data.fd = g_render_timer_fd };
        epoll_ctl(g_epoll_fd, EPOLL_CTL_ADD, g_render_timer_fd, &ev);
    }
    return 1;
}

static void
workspaces_cleanup(void)
{
    struct workspace *ws, *ws_tmp;
    wl_list_for_each_safe(ws, ws_tmp, &g_workspaces, link) {
        wl_list_remove(&ws->link);
        if (ws->handle)
            ext_workspace_handle_v1_destroy(ws->handle);
        free(ws->name);
        free(ws);
    }

    struct workspace_group *group, *group_tmp;
    wl_list_for_each_safe(group, group_tmp, &g_workspace_groups, link) {
        wl_list_remove(&group->link);
        if (group->handle)
            ext_workspace_group_handle_v1_destroy(group->handle);
        free(group);
    }

    if (g_workspace_mgr) {
        ext_workspace_manager_v1_destroy(g_workspace_mgr);
        g_workspace_mgr = NULL;
    }
}

static void
layout_cleanup(void)
{
    if (g_layout_mgr) {
        dwl_layout_manager_v1_destroy(g_layout_mgr);
        g_layout_mgr = NULL;
    }
}

static void
bar_cleanup(void)
{
    if (g_pointer.cursor_shape) wp_cursor_shape_device_v1_destroy(g_pointer.cursor_shape);
    if (g_pointer.pointer) wl_pointer_destroy(g_pointer.pointer);
    if (g_bar.frame_cb) { wl_callback_destroy(g_bar.frame_cb); g_bar.frame_cb = NULL; }
    if (g_bar.buffer) wl_buffer_destroy(g_bar.buffer);
    if (g_bar.pool.fd >= 0) {
        munmap(g_bar.pool.data, g_bar.pool.size);
        close(g_bar.pool.fd);
        if (g_bar.pool.wl_pool) wl_shm_pool_destroy(g_bar.pool.wl_pool);
    }
    if (g_bar.layer_surface) zwlr_layer_surface_v1_destroy(g_bar.layer_surface);
    if (g_bar.surface) wl_surface_destroy(g_bar.surface);
    if (g_bar.cairo) cairo_surface_destroy(g_bar.cairo);
    if (g_bar.cr) cairo_destroy(g_bar.cr);
    if (g_bar.layout) g_object_unref(g_bar.layout);
    pw_shutdown();
    workspaces_cleanup();
    layout_cleanup();
    if (g_xdg_wm_base) xdg_wm_base_destroy(g_xdg_wm_base);
    if (g_cursor_shape_mgr) wp_cursor_shape_manager_v1_destroy(g_cursor_shape_mgr);
    if (g_layer_shell) zwlr_layer_shell_v1_destroy(g_layer_shell);
    if (g_seat) wl_seat_destroy(g_seat);
    for (int i = 0; i < g_n_outputs; i++)
        wl_output_destroy(g_outputs[i].output);
    if (g_registry) wl_registry_destroy(g_registry);
    if (g_timer_fd >= 0) close(g_timer_fd);
    if (g_render_timer_fd >= 0) close(g_render_timer_fd);
    if (g_epoll_fd >= 0) close(g_epoll_fd);
    wl_display_disconnect(g_display);
}

/* ---- Modules ---- */
static void module_dispatch(struct module_result *r, struct item_def *item);

static void
mod_text(struct module_result *r, const char *s)
{
    r->text = strdup(s ? s : "");
}

static void
mod_clock(struct module_result *r, const char *fmt)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char buf[256];
    strftime(buf, sizeof(buf), fmt ? fmt : "%H:%M", tm);
    r->text = strdup(buf);
}

static void
mod_pipewire(struct module_result *r)
{
    pw_reconnect_check();

    float vol = 0.0f;
    int muted = 0, has_value = 0;
    pw_snapshot(&vol, &muted, &has_value);

    if (has_value) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.0f%%", vol);
        r->text = strdup(muted ? "muted" : buf);
    } else {
        r->text = strdup("--");
    }
}

static void
mod_layout(struct module_result *r, const char *fmt)
{
    char buf[64];

    if (!g_layout_symbol[0]) {
        r->text = strdup("");
        return;
    }
    snprintf(buf, sizeof(buf), fmt ? fmt : "%s", g_layout_symbol);
    r->text = strdup(buf);
}

static void
mod_group(struct module_result *r, struct item_def *items, int n)
{
    struct module_result *ch = calloc(n, sizeof(*ch));
    if (!ch) { r->text = strdup(""); return; }
    size_t total = 0;

    for (int i = 0; i < n; i++) {
        module_dispatch(&ch[i], &items[i]);
        if (ch[i].text) total += strlen(ch[i].text);
    }
    total += (n > 1) ? (n - 1) * GROUP_SPACES : 0;

    char *text = malloc(total + 1);
    if (!text) {
        for (int i = 0; i < n; i++) free(ch[i].text);
        free(ch);
        r->text = strdup(""); return;
    }
    text[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (ch[i].text) { strcat(text, ch[i].text); free(ch[i].text); }
        if (i < n - 1) {
            int len = GROUP_SPACES;
            for (int s = 0; s < len; s++) strcat(text, " ");
        }
    }
    free(ch);

    r->text = text;
}

static void
module_dispatch(struct module_result *r, struct item_def *item)
{
    r->text = NULL;

    switch (item->type) {
    case MOD_TEXT:      mod_text(r, item->format); break;
    case MOD_CLOCK:     mod_clock(r, item->format); break;
    case MOD_PIPEWIRE:  mod_pipewire(r); break;
    case MOD_GROUP:     mod_group(r, item->children, item->n_children); break;
    case MOD_LAUNCHER:  r->text = strdup(""); break;
    case MOD_WORKSPACES: r->text = strdup(""); break;
    case MOD_LAYOUT:    mod_layout(r, item->format); break;
    }
}

/* ---- Rendering ---- */
static void
measure_text(PangoLayout *layout, const char *text, int *w, int *h)
{
    pango_layout_set_font_description(layout, NULL);
    PangoFontDescription *fd = pango_font_description_from_string(FONT_FAMILY);
    pango_font_description_set_absolute_size(fd, FONT_SIZE * PANGO_SCALE);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(layout, text, -1);
    pango_layout_get_pixel_size(layout, w, h);
}

static int
workspace_name_seen(const struct workspace *ws)
{
    struct workspace *other;
    wl_list_for_each(other, &g_workspaces, link) {
        if (other == ws)
            return 0;
        if (other->name && ws->name && strcmp(other->name, ws->name) == 0)
            return 1;
    }
    return 0;
}

static int
workspace_name_active(const char *name)
{
    struct workspace *ws;
    wl_list_for_each(ws, &g_workspaces, link) {
        if (ws->name && strcmp(ws->name, name) == 0 &&
            (ws->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE))
            return 1;
    }
    return 0;
}

static void
render_workspaces(struct bar *b, struct item_def *item, double *x, double *left_w)
{
    if (!g_workspace_mgr)
        return;

    int drawn = 0;
    struct workspace *ws;
    wl_list_for_each(ws, &g_workspaces, link) {
        if (!ws->name || !ws->name[0])
            continue;
        if (workspace_name_seen(ws))
            continue;

        int tw, th;
        measure_text(b->layout, ws->name, &tw, &th);
        double y = (BAR_HEIGHT - th) / 2.0;

        if (g_pointer.hover_ws == ws)
            cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
        else
            cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
        cairo_move_to(b->cr, *x, y);
        pango_layout_set_text(b->layout, ws->name, -1);
        pango_cairo_show_layout(b->cr, b->layout);

        if (workspace_name_active(ws->name)) {
            int underline_y = (int)y + th - WORKSPACE_UNDERLINE_HEIGHT;
            if (underline_y < 0)
                underline_y = 0;
            cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
            cairo_rectangle(b->cr, *x, underline_y, tw, WORKSPACE_UNDERLINE_HEIGHT);
            cairo_fill(b->cr);
        }
        cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);

        if (g_n_hit_regions < MAX_HIT_REGIONS) {
            struct hit_region *hr = &g_hit_regions[g_n_hit_regions++];
            hr->x_min = *x;
            hr->x_max = *x + tw;
            hr->item = item;
            hr->ws = ws;
        }

        *x += tw + WORKSPACE_SPACING;
        *left_w += tw + WORKSPACE_SPACING;
        drawn = 1;
    }

    if (drawn) {
        *x -= WORKSPACE_SPACING;
        *left_w -= WORKSPACE_SPACING;
    }
}

static void
bar_render(struct bar *b)
{
    if (!b->configured || !b->cr) return;

    int w = b->width, h = b->height;

    float pw_volume = 0.0f;
    int pw_has_value = 0, pw_muted = 0;
    pw_snapshot(&pw_volume, &pw_muted, &pw_has_value);

    /* Reset hit regions */
    memset(g_hit_regions, 0, sizeof(g_hit_regions));
    g_n_hit_regions = 0;

    /* Clear */
    cairo_save(b->cr);
    cairo_set_operator(b->cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(b->cr);
    cairo_restore(b->cr);

    cairo_set_operator(b->cr, CAIRO_OPERATOR_OVER);

    /* ---- Draw bar background ---- */
    cairo_set_source_rgba(b->cr, BG_R, BG_G, BG_B, BG_A);
    cairo_rectangle(b->cr, 0, 0, w, BAR_HEIGHT);
    cairo_fill(b->cr);

    /* Foreground for text */
    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);

    double x = BAR_PADDING;
    int tw, th;
    struct module_result res;

    /* Left items */
    double left_w = 0;
    for (unsigned i = 0; i < N_LEFT_ITEMS; i++) {
        if (left_items[i].type == MOD_GROUP) {
            for (int j = 0; j < left_items[i].n_children; j++) {
                struct item_def *ch = &left_items[i].children[j];
                if (ch->type == MOD_LAUNCHER) {
                    measure_text(b->layout, " ", &tw, &th);
                    double pill_h = th * 0.55 - 2.0;
                    double pill_w = pill_h * 3.2;
                    double pill_r = pill_h / 2.0;
                    double pill_x = x;
                    double pill_y = (BAR_HEIGHT - pill_h) / 2.0;
                    if (g_pointer.hover_item == ch)
                        cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                    else
                        cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                    cairo_new_sub_path(b->cr);
                    cairo_arc(b->cr, pill_x + pill_w - pill_r, pill_y + pill_r, pill_r, -M_PI/2, M_PI/2);
                    cairo_arc(b->cr, pill_x + pill_r, pill_y + pill_r, pill_r, M_PI/2, -M_PI/2);
                    cairo_close_path(b->cr);
                    cairo_fill(b->cr);
                    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                    if (g_n_hit_regions < MAX_HIT_REGIONS) {
                        g_hit_regions[g_n_hit_regions].x_min = x;
                        g_hit_regions[g_n_hit_regions].x_max = x + pill_w;
                        g_hit_regions[g_n_hit_regions].item = ch;
                        g_n_hit_regions++;
                    }
                    x += pill_w + BAR_PADDING;
                    left_w += pill_w + BAR_PADDING;
                } else if (ch->type == MOD_WORKSPACES) {
                    render_workspaces(b, ch, &x, &left_w);
                } else {
                    module_dispatch(&res, ch);
                    if (res.text) {
                        if (ch->type == MOD_LAYOUT) {
                            x += WORKSPACE_SPACING;
                            left_w += WORKSPACE_SPACING;
                        }
                        measure_text(b->layout, res.text, &tw, &th);
                        double y = (BAR_HEIGHT - th) / 2.0;
                        if (g_pointer.hover_item == ch && ch->type != MOD_LAYOUT)
                            cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                        cairo_move_to(b->cr, x, y);
                        pango_layout_set_text(b->layout, res.text, -1);
                        pango_cairo_show_layout(b->cr, b->layout);
                        if (g_pointer.hover_item == ch && ch->type != MOD_LAYOUT)
                            cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                        if (g_n_hit_regions < MAX_HIT_REGIONS) {
                            g_hit_regions[g_n_hit_regions].x_min = x;
                            g_hit_regions[g_n_hit_regions].x_max = x + tw;
                            g_hit_regions[g_n_hit_regions].item = ch;
                            g_n_hit_regions++;
                        }
                        x += tw;
                        left_w += tw;
                    }
                    free(res.text);
                }
            }
        } else if (left_items[i].type == MOD_WORKSPACES) {
            render_workspaces(b, &left_items[i], &x, &left_w);
        } else {
            module_dispatch(&res, &left_items[i]);
            if (res.text) {
                measure_text(b->layout, res.text, &tw, &th);
                double y = (BAR_HEIGHT - th) / 2.0;
                if (g_pointer.hover_item == &left_items[i] && left_items[i].type != MOD_LAYOUT)
                    cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                cairo_move_to(b->cr, x, y);
                pango_layout_set_text(b->layout, res.text, -1);
                pango_cairo_show_layout(b->cr, b->layout);
                if (g_pointer.hover_item == &left_items[i] && left_items[i].type != MOD_LAYOUT)
                    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                if (g_n_hit_regions < MAX_HIT_REGIONS) {
                    g_hit_regions[g_n_hit_regions].x_min = x;
                    g_hit_regions[g_n_hit_regions].x_max = x + tw;
                    g_hit_regions[g_n_hit_regions].item = &left_items[i];
                    g_n_hit_regions++;
                }
                x += tw;
                left_w += tw;
            }
            free(res.text);
        }
    }

    /* Right items — measure + cache pass */
    double right_w = 0;
    struct { char *text; int w, h; } right_cache[MAX_HIT_REGIONS];
    int n_right_cached = 0;
    for (unsigned i = 0; i < N_RIGHT_ITEMS; i++) {
        if (right_items[i].type == MOD_GROUP) {
            for (int j = 0; j < right_items[i].n_children; j++) {
                struct item_def *ch = &right_items[i].children[j];
                module_dispatch(&res, ch);
                right_cache[n_right_cached].text = res.text;
                if (res.text) {
                    measure_text(b->layout, res.text, &right_cache[n_right_cached].w, &right_cache[n_right_cached].h);
                    if (ch->type == MOD_PIPEWIRE)
                        right_w += SLIDER_WIDTH + SLIDER_SPACING + right_cache[n_right_cached].w;
                    else
                        right_w += right_cache[n_right_cached].w;
                }
                n_right_cached++;
            }
        } else {
            module_dispatch(&res, &right_items[i]);
            right_cache[n_right_cached].text = res.text;
            if (res.text) {
                measure_text(b->layout, res.text, &right_cache[n_right_cached].w, &right_cache[n_right_cached].h);
                if (right_items[i].type == MOD_PIPEWIRE)
                    right_w += SLIDER_WIDTH + SLIDER_SPACING + right_cache[n_right_cached].w;
                else
                    right_w += right_cache[n_right_cached].w;
            }
            n_right_cached++;
        }
    }
    /* Right items — render pass using cache */
    x = w - right_w - BAR_PADDING;
    int ridx = 0;
    for (unsigned i = 0; i < N_RIGHT_ITEMS; i++) {
        if (right_items[i].type == MOD_GROUP) {
            for (int j = 0; j < right_items[i].n_children; j++) {
                struct item_def *ch = &right_items[i].children[j];
                char *text = right_cache[ridx].text;
                int tw = right_cache[ridx].w;
                int th = right_cache[ridx].h;
                ridx++;
                if (!text) continue;
                double y = (BAR_HEIGHT - th) / 2.0;
                if (ch->type == MOD_PIPEWIRE) {
                    double bar_y = (BAR_HEIGHT - SLIDER_HEIGHT) / 2.0;
                    double fill_w = 0;
                    if (pw_has_value)
                        fill_w = SLIDER_WIDTH * (pw_volume / PW_VOLUME_MAX);
                    if (fill_w > SLIDER_WIDTH) fill_w = SLIDER_WIDTH;
                    if (fill_w < 0) fill_w = 0;

                    cairo_set_source_rgba(b->cr, SLIDER_BG_R, SLIDER_BG_G, SLIDER_BG_B, SLIDER_BG_A);
                    cairo_rectangle(b->cr, x, bar_y, SLIDER_WIDTH, SLIDER_HEIGHT);
                    cairo_fill(b->cr);

                    cairo_set_source_rgba(b->cr, SLIDER_FILL_R, SLIDER_FILL_G, SLIDER_FILL_B, SLIDER_FILL_A);
                    cairo_rectangle(b->cr, x, bar_y, fill_w, SLIDER_HEIGHT);
                    cairo_fill(b->cr);

                    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);

                    double text_x = x + SLIDER_WIDTH + SLIDER_SPACING;
                    cairo_move_to(b->cr, text_x, y);
                    pango_layout_set_text(b->layout, text, -1);
                    pango_cairo_show_layout(b->cr, b->layout);

                    if (g_n_hit_regions < MAX_HIT_REGIONS) {
                        g_hit_regions[g_n_hit_regions].x_min = x;
                        g_hit_regions[g_n_hit_regions].x_max = x + SLIDER_WIDTH;
                        g_hit_regions[g_n_hit_regions].item = ch;
                        g_hit_regions[g_n_hit_regions].is_slider = 1;
                        g_hit_regions[g_n_hit_regions].slider_x_min = x;
                        g_hit_regions[g_n_hit_regions].slider_x_max = x + SLIDER_WIDTH;
                        g_n_hit_regions++;
                    }
                    x += SLIDER_WIDTH + SLIDER_SPACING + tw;
                } else {
                    if (g_pointer.hover_item == ch)
                        cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                    cairo_move_to(b->cr, x, y);
                    pango_layout_set_text(b->layout, text, -1);
                    pango_cairo_show_layout(b->cr, b->layout);
                    if (g_pointer.hover_item == ch)
                        cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                    if (g_n_hit_regions < MAX_HIT_REGIONS) {
                        g_hit_regions[g_n_hit_regions].x_min = x;
                        g_hit_regions[g_n_hit_regions].x_max = x + tw;
                        g_hit_regions[g_n_hit_regions].item = ch;
                        g_hit_regions[g_n_hit_regions].is_slider = 0;
                        g_n_hit_regions++;
                    }
                    x += tw;
                }
                free(text);
            }
        } else {
            char *text = right_cache[ridx].text;
            int tw = right_cache[ridx].w;
            int th = right_cache[ridx].h;
            ridx++;
            if (!text) continue;
            double y = (BAR_HEIGHT - th) / 2.0;
            if (right_items[i].type == MOD_PIPEWIRE) {
                double bar_y = (BAR_HEIGHT - SLIDER_HEIGHT) / 2.0;
                double fill_w = 0;
                if (pw_has_value)
                    fill_w = SLIDER_WIDTH * (pw_volume / PW_VOLUME_MAX);
                if (fill_w > SLIDER_WIDTH) fill_w = SLIDER_WIDTH;
                if (fill_w < 0) fill_w = 0;

                cairo_set_source_rgba(b->cr, SLIDER_BG_R, SLIDER_BG_G, SLIDER_BG_B, SLIDER_BG_A);
                cairo_rectangle(b->cr, x, bar_y, SLIDER_WIDTH, SLIDER_HEIGHT);
                cairo_fill(b->cr);

                cairo_set_source_rgba(b->cr, SLIDER_FILL_R, SLIDER_FILL_G, SLIDER_FILL_B, SLIDER_FILL_A);
                cairo_rectangle(b->cr, x, bar_y, fill_w, SLIDER_HEIGHT);
                cairo_fill(b->cr);

                cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);

                double text_x = x + SLIDER_WIDTH + SLIDER_SPACING;
                cairo_move_to(b->cr, text_x, y);
                pango_layout_set_text(b->layout, text, -1);
                pango_cairo_show_layout(b->cr, b->layout);

                if (g_n_hit_regions < MAX_HIT_REGIONS) {
                    g_hit_regions[g_n_hit_regions].x_min = x;
                    g_hit_regions[g_n_hit_regions].x_max = x + SLIDER_WIDTH;
                    g_hit_regions[g_n_hit_regions].item = &right_items[i];
                    g_hit_regions[g_n_hit_regions].is_slider = 1;
                    g_hit_regions[g_n_hit_regions].slider_x_min = x;
                    g_hit_regions[g_n_hit_regions].slider_x_max = x + SLIDER_WIDTH;
                    g_n_hit_regions++;
                }
                x += SLIDER_WIDTH + SLIDER_SPACING + tw;
            } else {
                if (g_pointer.hover_item == &right_items[i])
                    cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                cairo_move_to(b->cr, x, y);
                pango_layout_set_text(b->layout, text, -1);
                pango_cairo_show_layout(b->cr, b->layout);
                if (g_pointer.hover_item == &right_items[i])
                    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                if (g_n_hit_regions < MAX_HIT_REGIONS) {
                    g_hit_regions[g_n_hit_regions].x_min = x;
                    g_hit_regions[g_n_hit_regions].x_max = x + tw;
                    g_hit_regions[g_n_hit_regions].item = &right_items[i];
                    g_hit_regions[g_n_hit_regions].is_slider = 0;
                    g_n_hit_regions++;
                }
                x += tw;
            }
            free(text);
        }
    }

    /* Center items */
    double center_w = 0;
    for (unsigned i = 0; i < N_CENTER_ITEMS; i++) {
        if (center_items[i].type == MOD_GROUP) {
            for (int j = 0; j < center_items[i].n_children; j++) {
                module_dispatch(&res, &center_items[i].children[j]);
                if (res.text) {
                    measure_text(b->layout, res.text, &tw, &th);
                    center_w += tw;
                }
                free(res.text);
            }
        } else {
            module_dispatch(&res, &center_items[i]);
            if (res.text) {
                measure_text(b->layout, res.text, &tw, &th);
                center_w += tw;
            }
            free(res.text);
        }
    }
    double avail = w;
    double cx = (avail > center_w) ? (avail - center_w) / 2.0 : 0;
    for (unsigned i = 0; i < N_CENTER_ITEMS; i++) {
        if (center_items[i].type == MOD_GROUP) {
            for (int j = 0; j < center_items[i].n_children; j++) {
                struct item_def *ch = &center_items[i].children[j];
                module_dispatch(&res, ch);
                if (res.text) {
                    measure_text(b->layout, res.text, &tw, &th);
                    double y = (BAR_HEIGHT - th) / 2.0;
                    if (g_pointer.hover_item == ch && ch->type != MOD_CLOCK)
                        cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                    cairo_move_to(b->cr, cx, y);
                    pango_layout_set_text(b->layout, res.text, -1);
                    pango_cairo_show_layout(b->cr, b->layout);
                    if (g_pointer.hover_item == ch && ch->type != MOD_CLOCK)
                        cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                    if (g_n_hit_regions < MAX_HIT_REGIONS) {
                        g_hit_regions[g_n_hit_regions].x_min = cx;
                        g_hit_regions[g_n_hit_regions].x_max = cx + tw;
                        g_hit_regions[g_n_hit_regions].item = ch;
                        g_n_hit_regions++;
                    }
                    cx += tw;
                }
                free(res.text);
            }
        } else {
            module_dispatch(&res, &center_items[i]);
            if (res.text) {
                measure_text(b->layout, res.text, &tw, &th);
                double y = (BAR_HEIGHT - th) / 2.0;
                if (g_pointer.hover_item == &center_items[i] && center_items[i].type != MOD_CLOCK)
                    cairo_set_source_rgba(b->cr, HOVER_R, HOVER_G, HOVER_B, HOVER_A);
                cairo_move_to(b->cr, cx, y);
                pango_layout_set_text(b->layout, res.text, -1);
                pango_cairo_show_layout(b->cr, b->layout);
                if (g_pointer.hover_item == &center_items[i] && center_items[i].type != MOD_CLOCK)
                    cairo_set_source_rgba(b->cr, FG_R, FG_G, FG_B, FG_A);
                if (g_n_hit_regions < MAX_HIT_REGIONS) {
                    g_hit_regions[g_n_hit_regions].x_min = cx;
                    g_hit_regions[g_n_hit_regions].x_max = cx + tw;
                    g_hit_regions[g_n_hit_regions].item = &center_items[i];
                    g_n_hit_regions++;
                }
                cx += tw;
            }
            free(res.text);
        }
    }

    /* Commit buffer */
    cairo_surface_flush(b->cairo);
    int stride = cairo_image_surface_get_stride(b->cairo);
    int phys_w = w * b->scale;
    int phys_h = h * b->scale;
    if (!b->buffer)
        b->buffer = pool_create_buffer(b, 0, phys_w, phys_h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_surface_set_buffer_scale(b->surface, b->scale);
    wl_surface_attach(b->surface, b->buffer, 0, 0);
    wl_surface_damage_buffer(b->surface, 0, 0, phys_w, phys_h);
    if (b->frame_cb) wl_callback_destroy(b->frame_cb);
    b->frame_cb = wl_surface_frame(b->surface);
    wl_callback_add_listener(b->frame_cb, &frame_listener, b);
    b->frame_pending = 1;
    wl_surface_commit(b->surface);
}

/* ---- Event loop ---- */
static void
render_timer_set(int enable)
{
    if (g_render_timer_fd < 0) return;
    struct itimerspec its = { 0 };
    if (enable) {
        its.it_interval = (struct timespec){ 0, 16000000 };
        its.it_value    = (struct timespec){ 0, 16000000 };
    }
    timerfd_settime(g_render_timer_fd, 0, &its, NULL);
}

static void
bar_run(void)
{
    struct epoll_event events[16];
    while (g_running) {
        while (wl_display_prepare_read(g_display) != 0)
            wl_display_dispatch_pending(g_display);
        if (wl_display_flush(g_display) != 0 && errno == EAGAIN) {
            wl_display_cancel_read(g_display);
            usleep(1000);
        } else {
        int n = epoll_wait(g_epoll_fd, events, 16, 500);

        int wl_readable = 0;
        for (int i = 0; i < n; i++) {
            if (events[i].data.fd == g_wl_fd) { wl_readable = 1; break; }
        }
        if (wl_readable) wl_display_read_events(g_display);
        else            wl_display_cancel_read(g_display);
        wl_display_dispatch_pending(g_display);

        for (int i = 0; i < n; i++) {
            if (events[i].data.fd == g_wl_fd) {
            } else if (events[i].data.fd == g_timer_fd) {
                uint64_t exp = 0;
                if (read(g_timer_fd, &exp, sizeof(exp)) == sizeof(exp))
                    g_bar.needs_render = 1;
            } else if (events[i].data.fd == g_render_timer_fd) {
                uint64_t exp = 0;
                if (read(g_render_timer_fd, &exp, sizeof(exp))) {}
                if (g_pointer.dragging) g_bar.needs_render = 1;
            }
        }
        if (g_bar.needs_render && g_bar.configured && !g_bar.frame_pending) {
            bar_render(&g_bar);
            g_bar.needs_render = 0;
        }
        pw_reconnect_check();
        }
    }
}

/* ---- Main ---- */
int
main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    install_signal_handlers();
    memset(&g_bar, 0, sizeof(g_bar));
    g_bar.pool.fd = -1;
    g_bar.scale = 1;
    g_pw.retry_delay_ms = 250;
    if (!wayland_setup()) return 1;
    if (!event_loop_setup()) return 1;
    pw_connect();
    bar_run();
    bar_cleanup();
    return 0;
}
