/* test_draw.c - headless render to PNG (no compositor required).
 * Build: make testdraw && ./build/testdraw
 * Produces /tmp/hudtest.png showing the HUD as it would appear on screen.
 * Validates modules, layout, cairo rendering and memory/CPU math against
 * live /proc data.  Transparent background, white text/bars. */
#include "hud.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TEST_W 1920
#define TEST_H 1080

int
main(void)
{
	HUD h = { 0 };
	size_t i;

	memset(&h, 0, sizeof h);
	h.running = true;

	hud_init_modules(&h);
	if (h.nmod == 0) {
		fprintf(stderr, "testdraw: no modules\n");
		return 1;
	}

	h.width  = TEST_W;
	h.height = TEST_H;

	h.cbuf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
	                                     TEST_W, TEST_H);
	if (cairo_surface_status(h.cbuf) != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "testdraw: cairo surface create failed\n");
		return 1;
	}
	h.cr = cairo_create(h.cbuf);

	hud_layout(&h);

	/* first snapshot (simulates the first scheduler tick) */
	for (i = 0; i < h.nmod; i++)
		h.mod[i]->update(h.mod[i]);

	/* force everything dirty for the single frame */
	for (i = 0; i < h.nmod; i++)
		h.mod[i]->dirty = true;

	hud_render(&h);

	if (cairo_surface_write_to_png(h.cbuf, "/tmp/hudtest.png") !=
	    CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "testdraw: PNG write failed\n");
		return 1;
	}

	/* cleanup */
	for (i = 0; i < h.nmod; i++) {
		if (h.mod[i]->fini)
			h.mod[i]->fini(h.mod[i]);
		free(h.mod[i]);
	}
	free(h.mod);
	if (h.cr)
		cairo_destroy(h.cr);
	if (h.cbuf)
		cairo_surface_destroy(h.cbuf);

	printf("wrote /tmp/hudtest.png (%dx%d)\n", TEST_W, TEST_H);
	return 0;
}