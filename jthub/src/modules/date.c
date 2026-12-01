/* date.c - full date line under the clock (strftime-configurable) */
#include "core.h"
#include "ui.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
	char date[64];
} DatePriv;

static bool
date_init(Module *m)
{
	DatePriv *p = m->priv = calloc(1, sizeof *p);
	return p != NULL;
}

static bool
date_update(Module *m)
{
	DatePriv *p = m->priv;
	struct tm tm;
	time_t t = time(NULL);

	localtime_r(&t, &tm);

	char date[64];
	strftime(date, sizeof date, date_fmt, &tm);

	if (!strcmp(date, p->date))
		return false;

	memcpy(p->date, date, sizeof date);
	return true;
}

static void
date_draw(Module *m, cairo_t *cr)
{
	DatePriv *p = m->priv;

	ui_clear(cr, m->region.w, m->region.h);
	ui_center_text(cr, m->region.w, 0, m->region.h,
	               p->date, date_font_size, false,
	               NULL, NULL, NULL, NULL);
}

static void
date_fini(Module *m)
{
	free(m->priv);
}

Module *
date_new(void)
{
	Module *m = calloc(1, sizeof *m);

	m->init = date_init;
	m->update = date_update;
	m->draw = date_draw;
	m->fini = date_fini;
	return m;
}