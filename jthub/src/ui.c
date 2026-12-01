/* ui.c - white-on-transparent text and solid bar drawing helpers */
#include "ui.h"
#include "config.h"

#include <math.h>
#include <stdio.h>

static void
set_color(cairo_t *cr, uint32_t argb)
{
	cairo_set_source_rgba(cr,
	    ((argb >> 16) & 0xff) / 255.0,
	    ((argb >>  8) & 0xff) / 255.0,
	    ((argb >>  0) & 0xff) / 255.0,
	    ((argb >> 24) & 0xff) / 255.0);
}

static void
apply_font(cairo_t *cr, double size, bool bold)
{
	cairo_select_font_face(cr,
	    font_family,
	    CAIRO_FONT_SLANT_NORMAL,
	    bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, size);
}

void
ui_clear(cairo_t *cr, int w, int h)
{
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	set_color(cr, 0x00000000);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	cairo_restore(cr);
}

void
ui_measure(cairo_t *cr, const char *s, double size, bool bold,
           double *w, double *h, double *bearing)
{
	cairo_text_extents_t ex;

	apply_font(cr, size, bold);
	cairo_text_extents(cr, s, &ex);
	if (w) *w = ex.width;
	if (h) *h = ex.height;
	if (bearing) *bearing = ex.y_bearing;
}

double
ui_font_height(cairo_t *cr, double size, bool bold)
{
	cairo_font_extents_t fe;

	apply_font(cr, size, bold);
	cairo_font_extents(cr, &fe);
	return fe.ascent + fe.descent;
}

void
ui_text(cairo_t *cr, const char *s, double size, bool bold,
        double x, double baseline_y)
{
	apply_font(cr, size, bold);
	set_color(cr, fg_color);
	cairo_move_to(cr, x, baseline_y);
	cairo_show_text(cr, s);
}

void
ui_center_text(cairo_t *cr, double w, double box_y, double box_h,
               const char *s, double size, bool bold,
               double *out_x, double *out_y, double *out_w, double *out_h)
{
	cairo_text_extents_t ex;

	apply_font(cr, size, bold);
	set_color(cr, fg_color);
	cairo_text_extents(cr, s, &ex);

	double x = (w - ex.width) / 2.0 - ex.x_bearing;
	double base = box_y + (box_h - ex.height) / 2.0 - ex.y_bearing;

	cairo_move_to(cr, x, base);
	cairo_show_text(cr, s);

	if (out_x) *out_x = x + ex.x_bearing;
	if (out_y) *out_y = base + ex.y_bearing;
	if (out_w) *out_w = ex.width;
	if (out_h) *out_h = ex.height;
}

/* Rounded-rectangle path; radius clamped so the ends never cross.
 * Degenerates to a plain rectangle when the radius is trivial. */
static void
round_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	double rr = r;

	if (rr > h / 2.0)
		rr = h / 2.0;
	if (rr > w / 2.0)
		rr = w / 2.0;
	if (rr < 0.5) {
		cairo_rectangle(cr, x, y, w, h);
		return;
	}

	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI / 2, 0);
	cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI / 2);
	cairo_arc(cr, x + rr, y + h - rr, rr, M_PI / 2, M_PI);
	cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 3 / 2);
	cairo_close_path(cr);
}

void
ui_lane(cairo_t *cr, Module *m, int region_w, int region_h)
{
	char pct_buf[sizeof m->text];
	double lh, lb, pct_w, pct_h, pct_b, bar_x, bar_w, pct_x;

	ui_clear(cr, region_w, region_h);

	/* --- label (left-aligned in a fixed column) --- */
	ui_measure(cr, m->label, lane_font_size, false, NULL, &lh, &lb);
	ui_text(cr, m->label, lane_font_size, false,
	        0, (region_h - lh) / 2.0 - lb);

	/* --- value (right-aligned in a fixed column) --- */
	if (m->text[0])
		snprintf(pct_buf, sizeof pct_buf, "%s", m->text);
	else
		snprintf(pct_buf, sizeof pct_buf, "%d%%", m->percent);
	ui_measure(cr, pct_buf, lane_font_size, false, &pct_w, &pct_h, &pct_b);
	pct_x = region_w - lane_value_w;
	ui_text(cr, pct_buf, lane_font_size, false,
	        pct_x + (lane_value_w - pct_w),
	        (region_h - pct_h) / 2.0 - pct_b);

	/* --- bar fills the fixed space between label and value columns --- */
	bar_x = lane_label_w + lane_gap;
	bar_w = pct_x - bar_x - lane_gap;
	if (bar_w < 8)
		bar_w = 8;

	double bar_y = (region_h - bar_h) / 2.0;

	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, bar_track_alpha / 255.0);
	round_rect(cr, bar_x, bar_y, bar_w, bar_h, bar_radius);
	cairo_fill(cr);
	cairo_restore(cr);

	if (m->percent > 0) {
		double fill_w = bar_w * (m->percent / 100.0);

		cairo_save(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		set_color(cr, fg_color);
		round_rect(cr, bar_x, bar_y, fill_w, bar_h, bar_radius);
		cairo_fill(cr);
		cairo_restore(cr);
	}
}