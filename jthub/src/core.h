/* core.h - shared types for the HUD module system */
#ifndef CORE_H
#define CORE_H

#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include <cairo.h>

struct HUD;

/* A screen-aligned rectangle, in surface coordinates. */
typedef struct {
	int x, y, w, h;
} Region;

/* One active HUD element.
 *
 * Lifecycle:
 *   spawn()  -> zeroed Module                    (compile-time, in config.h)
 *   init()   -> allocates priv, opens descriptors, sets up state
 *   update() -> called by the scheduler every interval_ms; return true
 *               when the module's pixels should be redrawn
 *   draw()   -> rasterize into cr (already clipped + translated to region)
 *   fini()   -> release priv resources
 *
 * update() and draw() are the only per-tick calls. The scheduler never
 * calls a module that is not scheduled due, so adding modules adds
 * exactly one update()/draw() per tick for that module and nothing more.
 */
typedef struct Module {
	const char *name;          /* identifier, from config.h */
	const char *label;         /* caption shown for bar modules, or NULL */
	uint32_t    interval_ms;   /* poll cadence */
	void       *priv;          /* module-owned state, allocated in init() */

	int         percent;       /* 0..100, maintained by update() for bar
	                              modules; consumed by ui_lane() */
	char        text[32];      /* optional right-hand label; if non-empty,
	                              ui_lane() shows it instead of the
	                              percentage.  Use e.g. "%d%%" when the
	                              percent must still print. */

	Region      region;        /* placement on the surface, set by hud */

	uint64_t    next_ms;       /* scheduler bookkeeping (CLOCK_MONOTONIC) */
	bool        dirty;         /* scheduler bookkeeping: needs a redraw */

	bool (*init)(struct Module *m);
	bool (*update)(struct Module *m);
	void (*draw)(struct Module *m, cairo_t *cr);
	void (*fini)(struct Module *m);
} Module;

/* A compile-time module declaration, listed in config.h.
 * lint: spawn() must return a static (or heap) Module, never an automatic. */
typedef struct {
	const char *name;
	const char *label;         /* bar caption; NULL -> text-only module */
	uint32_t    interval_ms;
	Module *(*spawn)(void);
} ModuleSpec;

#endif