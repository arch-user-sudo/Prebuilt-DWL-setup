/* memory.c - RAM utilisation, read from /proc/meminfo with the same
 * accounting htop (and slstatus' ram_perc) uses:
 *   used = total - free - buffers - cached - sreclaimable + shmem       */
#include "core.h"
#include "ui.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMINFO_MAX 16384

typedef struct {
	long long last; /* last reported used kB */
} MemPriv;

static bool
memory_init(Module *m)
{
	MemPriv *p = m->priv = calloc(1, sizeof *p);
	return p != NULL;
}

/* read the kB value of the named meminfo key (e.g. "MemTotal") */
static long long
meminfo_key(const char *buf, const char *key)
{
	const char *p = strstr(buf, key);

	if (!p)
		return -1;
	p += strlen(key);
	while (*p == ' ' || *p == '\t')
		p++;
	return strtoll(p, NULL, 10);
}

static bool
memory_update(Module *m)
{
	MemPriv *p = m->priv;
	static char buf[MEMINFO_MAX];
	FILE *fp;
	long long total, free, buffers, cached, shmem, sreclaimable, used;
	int pct;

	if (!(fp = fopen("/proc/meminfo", "r")))
		return false;
	size_t got = fread(buf, 1, sizeof buf - 1, fp);
	fclose(fp);
	buf[got] = '\0';

	total       = meminfo_key(buf, "MemTotal:");
	free        = meminfo_key(buf, "MemFree:");
	buffers     = meminfo_key(buf, "Buffers:");
	cached      = meminfo_key(buf, "Cached:");
	shmem       = meminfo_key(buf, "Shmem:");
	sreclaimable = meminfo_key(buf, "SReclaimable:");

	if (total <= 0 || free < 0 || buffers < 0 || cached < 0 ||
	    shmem < 0 || sreclaimable < 0)
		return false;

	used = total - free - buffers - cached - sreclaimable + shmem;
	if (used < 0)
		used = 0;

	pct = (int)(100 * used / total);
	if (pct > 100) pct = 100;

	double mb = (double)used / 1024.0;
	if (mb >= 1024.0)
		snprintf(m->text, sizeof m->text, "%.1fGB", mb / 1024.0);
	else
		snprintf(m->text, sizeof m->text, "%.0fMB", mb);

	m->percent = pct;
	if (used == p->last)
		return false;
	p->last = used;
	return true;
}

static void
memory_draw(Module *m, cairo_t *cr)
{
	ui_lane(cr, m, m->region.w, m->region.h);
}

static void
memory_fini(Module *m)
{
	free(m->priv);
}

Module *
memory_new(void)
{
	Module *m = calloc(1, sizeof *m);

	m->init = memory_init;
	m->update = memory_update;
	m->draw = memory_draw;
	m->fini = memory_fini;
	return m;
}