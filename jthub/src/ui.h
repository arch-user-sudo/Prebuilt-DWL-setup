/* ui.h - drawing helpers for white-on-transparent text and solid bars */
#ifndef UI_H
#define UI_H

#include "core.h"

/* Fill the current clip with fully transparent black. */
void ui_clear(cairo_t *cr, int w, int h);

/* Centered, or explicitly placed, text (all coords in local space). */
void ui_measure(cairo_t *cr, const char *s, double size, bool bold,
                double *w, double *h, double *bearing);

/* Ascent + descent for the font at the given size; the row height the
 * text actually needs (independent of the string). */
double ui_font_height(cairo_t *cr, double size, bool bold);

void ui_text(cairo_t *cr, const char *s, double size, bool bold,
             double x, double baseline_y);

/* Center the ink box of s inside the rectangle starting at (0, box_y)
 * with the given width/height; returns the ink rect if out_* non-NULL. */
void ui_center_text(cairo_t *cr, double w, double box_y, double box_h,
                    const char *s, double size, bool bold,
                    double *out_x, double *out_y,
                    double *out_w, double *out_h);

/* A usage-bar lane: label on the left, bar fill per m->percent, and the
 * numeric percentage right-aligned.  region is the local bounding box. */
void ui_lane(cairo_t *cr, Module *m, int region_w, int region_h);

#endif