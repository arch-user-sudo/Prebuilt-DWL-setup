/* cpu.c - CPU utilisation (deltas of /proc/stat, slstatus formula) */
#include "core.h"
#include "ui.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	long double prev[7]; /* user nice system idle iowait irq softirq */
	bool has;
	int last;
} CpuPriv;

static bool
cpu_init(Module *m)
{
	CpuPriv *p = m->priv = calloc(1, sizeof *p);
	return p != NULL;
}

static bool
cpu_update(Module *m)
{
	CpuPriv *p = m->priv;
	FILE *fp;
	long double cur[7];
	int pct, i;

	if (!(fp = fopen("/proc/stat", "r")))
		return false;

	int n = fscanf(fp, "%*s %Lf %Lf %Lf %Lf %Lf %Lf %Lf",
	               &cur[0], &cur[1], &cur[2], &cur[3],
	               &cur[4], &cur[5], &cur[6]);
	fclose(fp);
	if (n != 7)
		return false;

	if (!p->has) {
		memcpy(p->prev, cur, sizeof cur);
		p->has = true;
		p->last = 0;
		return true;
	}

	long double total = 0, busy = 0;
	for (i = 0; i < 7; i++) {
		long double d = cur[i] - p->prev[i];
		total += d;
		if (i == 0 || i == 1 || i == 2 || i == 5 || i == 6)
			busy += d;
	}
	memcpy(p->prev, cur, sizeof cur);

	pct = total > 0 ? (int)(100.0 * busy / total) : 0;
	if (pct > 100) pct = 100;
	if (pct < 0) pct = 0;

	m->percent = pct;
	if (pct == p->last)
		return false;
	p->last = pct;
	return true;
}

static void
cpu_draw(Module *m, cairo_t *cr)
{
	ui_lane(cr, m, m->region.w, m->region.h);
}

static void
cpu_fini(Module *m)
{
	free(m->priv);
}

Module *
cpu_new(void)
{
	Module *m = calloc(1, sizeof *m);

	m->init = cpu_init;
	m->update = cpu_update;
	m->draw = cpu_draw;
	m->fini = cpu_fini;
	return m;
}