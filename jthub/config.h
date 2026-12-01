/* config.def.h - jthub compile-time configuration (dwl-style)
 *
 * Copy to config.h to customise; config.h is generated automatically
 * from this file on the first `make` if it does not already exist.
 */
#ifndef CONFIG_H
#define CONFIG_H

#include "src/core.h"

/* ===================================================================
 * Typography
 * =================================================================== */
static const char  font_family[]       = "sans-serif";
static const int    clock_font_size     = 112;   /* HH:MM          */
static const int    date_font_size      = 28;    /* day of week etc  */
static const int    lane_font_size      = 22;    /* bar labels/nums  */

/* ===================================================================
 * Colours  (ARGB — 0xAARRGGBB, premultiplied)
 * =================================================================== */
static const uint32_t fg_color          = 0xFFFFFFFF; /* plain white */
static const int      bar_track_alpha   = 0x2E;       /* 18 % white  */

/* ===================================================================
 * Bar / lane geometry
 * =================================================================== */
static const int   bar_h                = 10;   /* bar thickness px    */
static const int   bar_radius           = 5;    /* rounded corner radius px */
static const int   lane_gap            = 14;    /* space label↔bar↔pct */
static const float lane_ratio          = 0.50f;  /* lane width vs screen */
static const int   lane_max_w          = 520;    /* cap in px           */
static const int   lane_label_w        = 56;    /* fixed label column  */
static const int   lane_value_w        = 80;    /* fixed value column  */

/* ===================================================================
 * Layout (vertical centres expressed as fractions of screen height)
 * =================================================================== */
static const float clock_y_frac        = 0.32f;  /* top of clock row   */
static const float date_y_frac         = 0.52f;  /* top of date row    */
static const float usage_y_frac        = 0.62f;  /* first bar lane     */
static const int   lane_h              = 44;     /* each bar lane height */
static const int   lane_v_gap          = 18;     /* gap between lanes   */

/* ===================================================================
 * Time formatting  (strftime)
 * =================================================================== */
static const char  clock_fmt[]         = "%H:%M";
static const char  date_fmt[]          = "%A, %B %e";

/* ===================================================================
 * Module schedule  — add more modules here and call their spawn()
 * in the list below.  Order = top-to-bottom on screen (bars only;
 * the clock and date regions are placed by the fixed layout).
 *
 * To add a new module: create src/modules/yourmod.c, declare a
 * `Module *yourmod_new(void)` that returns a heap Module with the
 * five function pointers filled, and append it here.
 * =================================================================== */

/* module constructors — defined in their respective .c files */
Module *clock_new(void);
Module *date_new(void);
Module *cpu_new(void);
Module *memory_new(void);

static const ModuleSpec modules[] = {
	/*   name      label    interval_ms  spawn    */
	{  "clock",   NULL,       1000,      clock_new   },
	{  "date",    NULL,       1000,      date_new    },
	{  "cpu",     "CPU",       1000,     cpu_new     },
	{  "memory",  "MEM",       1000,     memory_new  },
};

#define NUM_MODULES (sizeof modules / sizeof modules[0])

#endif
