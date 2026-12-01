#ifndef CONFIG_H
#define CONFIG_H

/* Bar configuration */
#define BAR_HEIGHT      20
#define BAR_LAYER       ZWLR_LAYER_SHELL_V1_LAYER_TOP
#define BAR_ANCHOR_TOP  1
#define BAR_PADDING     10

/* Font */
#define FONT_FAMILY     "Liberation"
#define FONT_SIZE       14.0

/* Colors (0.0 - 1.0) */
#define BG_R            0.01
#define BG_G            0.01
#define BG_B            0.01
#define BG_A            1.0

#define FG_R            1.0
#define FG_G            1.0
#define FG_B            1.0
#define FG_A            1.0

/* Clock */
#define CLOCK_FORMAT    "%a %d %b %I:%M %p"
#define CLOCK_INTERVAL  1.0

/* PipeWire */
#define PW_POLL_INTERVAL 2.0
#define PW_SCROLL_STEP   5.0
#define PW_VOLUME_MIN    0.0
#define PW_VOLUME_MAX    100.0

/* Volume slider */
#define SLIDER_WIDTH    80
#define SLIDER_HEIGHT   4
#define SLIDER_BG_R     0.3
#define SLIDER_BG_G     0.3
#define SLIDER_BG_B     0.3
#define SLIDER_BG_A     1.0
#define SLIDER_FILL_R   1.0
#define SLIDER_FILL_G   1.0
#define SLIDER_FILL_B   1.0
#define SLIDER_FILL_A   1.0
#define SLIDER_SPACING  6

/* Group spacing */
#define GROUP_SPACES    8

/* Workspaces */
#define WORKSPACE_SPACING           12
#define WORKSPACE_UNDERLINE_HEIGHT  1

/* Hover color for bar items */
#define HOVER_R         0.25
#define HOVER_G         0.25
#define HOVER_B         0.25
#define HOVER_A         1.0


/* Item definitions */
enum module_type {
    MOD_GROUP,
    MOD_TEXT,
    MOD_CLOCK,
    MOD_PIPEWIRE,
    MOD_LAUNCHER,
    MOD_WORKSPACES,
    MOD_LAYOUT,
};

struct item_def {
    enum module_type type;
    const char *format;
    struct item_def *children;
    int n_children;
    const char *on_click;
    const char *on_scroll_up;
    const char *on_scroll_down;
};

/* ---- Layout ---- */
static struct item_def left_children[] = {
    {
        .type = MOD_LAUNCHER,
        .on_click = "$HOME/BashScripts/fuzzel.sh",
    },
    {
        .type = MOD_WORKSPACES,
    },
    {
        .type = MOD_LAYOUT,
    },
    {
    	.type = MOD_TEXT,
	.format = "    Speedtest",
	.on_click = "$HOME/BashScripts/speedtest.sh",
	},
    {
    	.type = MOD_TEXT,
	.format = "   Networks",
	.on_click = "$HOME/BashScripts/networks.sh",
	},
    {
    	.type = MOD_TEXT,
	.format = "   Screenshot",
	.on_click = "$HOME/BashScripts/screenshot.sh",
	},
};

static struct item_def center_children[] = {
    {
        .type = MOD_CLOCK,
        .format = CLOCK_FORMAT,
    },
};

static struct item_def right_children[] = {

    {
        .type = MOD_PIPEWIRE,
        .on_scroll_up   = "+5%",
        .on_scroll_down  = "-5%",
       /* .on_click        = "toggle",*/
    },

   /* {
    	.type = MOD_TEXT,
	.format = "  󰋱",
	.on_click = "$HOME/BashScripts/screenshot.sh",

	},
	{
    	.type = MOD_TEXT,
	.format = "  󰂯",
	.on_click = "$HOME/BashScripts/bluetui.sh",

	},*/
    

};


static struct item_def left_items[] = {
    { .type = MOD_GROUP, .children = left_children, .n_children = sizeof(left_children) / sizeof(left_children[0]) },
};

static struct item_def center_items[] = {
    { .type = MOD_GROUP, .children = center_children, .n_children = sizeof(center_children) / sizeof(center_children[0]) },
};

static struct item_def right_items[] = {
    { .type = MOD_GROUP, .children = right_children, .n_children = sizeof(right_children) / sizeof(right_children[0]) },
};

#define N_LEFT_ITEMS    (sizeof(left_items) / sizeof(left_items[0]))
#define N_CENTER_ITEMS  (sizeof(center_items) / sizeof(center_items[0]))
#define N_RIGHT_ITEMS   (sizeof(right_items) / sizeof(right_items[0]))

#endif /* CONFIG_H */
