/* clock.c - big Android-lockscreen-style clock (HH:MM) */
#include "core.h"
#include "ui.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
	char time[8];
} ClockPriv;

static bool
clock_init(Module *m)
{
	ClockPriv *p = m->priv = calloc(1, sizeof *p);
	return p != NULL;
}

static bool
clock_update(Module *m)
{
	ClockPriv *p = m->priv;
	struct tm tm;
	time_t t = time(NULL);

	localtime_r(&t, &tm);

	char time[8];
	strftime(time, sizeof time, clock_fmt, &tm);

	if (!strcmp(time, p->time))
		return false;

	memcpy(p->time, time, sizeof time);
	return true;
}

static void
clock_draw(Module *m, cairo_t *cr)
{
	ClockPriv *p = m->priv;
	double tw, th, tb, x0, base;

	ui_clear(cr, m->region.w, m->region.h);

	ui_measure(cr, p->time, clock_font_size, true, &tw, &th, &tb);

	x0 = (m->region.w - tw) / 2.0;
	base = (m->region.h - th) / 2.0 - tb;
	ui_text(cr, p->time, clock_font_size, true, x0, base);
}

static void
clock_fini(Module *m)
{
	free(m->priv);
}

Module *
clock_new(void)
{
	Module *m = calloc(1, sizeof *m);

	m->init = clock_init;
	m->update = clock_update;
	m->draw = clock_draw;
	m->fini = clock_fini;
	return m;
}