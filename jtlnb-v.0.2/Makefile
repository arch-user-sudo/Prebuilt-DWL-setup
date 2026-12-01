CC = gcc
CFLAGS = -march=native -O2 -flto -pipe -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -std=c11 -D_GNU_SOURCE
CFLAGS += $(shell pkg-config --cflags wayland-client cairo pangocairo pango glib-2.0 libpipewire-0.3)
LDFLAGS = $(shell pkg-config --libs wayland-client cairo pangocairo pango glib-2.0 libpipewire-0.3) -lm

PROTOCOL_DIR = protocols
BUILD_DIR = build

WAYLAND_SCANNER = wayland-scanner

# Protocol XMLs
LAYER_SHELL_XML = $(PROTOCOL_DIR)/wlr-layer-shell-unstable-v1.xml
XDG_SHELL_XML = /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
CURSOR_SHAPE_XML = /usr/share/wayland-protocols/staging/cursor-shape/cursor-shape-v1.xml
TABLET_V2_XML = /usr/share/wayland-protocols/stable/tablet/tablet-v2.xml
EXT_WORKSPACE_XML = $(shell pkg-config --variable=pkgdatadir wayland-protocols)/staging/ext-workspace/ext-workspace-v1.xml
TOPLEVEL_MGMT_XML = $(PROTOCOL_DIR)/wlr-foreign-toplevel-management-unstable-v1.xml
LAYOUT_XML = $(PROTOCOL_DIR)/dwl-layout-v1.xml

# Generated protocol sources
LAYER_SHELL_CLIENT = $(BUILD_DIR)/wlr-layer-shell-unstable-v1-client-protocol.c
LAYER_SHELL_HEADER = $(BUILD_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h
XDG_SHELL_CLIENT = $(BUILD_DIR)/xdg-shell-protocol.c
XDG_SHELL_HEADER = $(BUILD_DIR)/xdg-shell-client-protocol.h
CURSOR_SHAPE_CLIENT = $(BUILD_DIR)/cursor-shape-v1-protocol.c
CURSOR_SHAPE_HEADER = $(BUILD_DIR)/cursor-shape-v1-client-protocol.h
TABLET_V2_CLIENT = $(BUILD_DIR)/tablet-v2-protocol.c
TABLET_V2_HEADER = $(BUILD_DIR)/tablet-v2-client-protocol.h
EXT_WORKSPACE_CLIENT = $(BUILD_DIR)/ext-workspace-v1-protocol.c
EXT_WORKSPACE_HEADER = $(BUILD_DIR)/ext-workspace-v1-client-protocol.h
TOPLEVEL_MGMT_CLIENT = $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-protocol.c
TOPLEVEL_MGMT_HEADER = $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h
LAYOUT_CLIENT = $(BUILD_DIR)/dwl-layout-v1-protocol.c
LAYOUT_HEADER = $(BUILD_DIR)/dwl-layout-v1-client-protocol.h

SRCS = jtlnb.c $(LAYER_SHELL_CLIENT) $(XDG_SHELL_CLIENT) $(CURSOR_SHAPE_CLIENT) $(TABLET_V2_CLIENT) $(EXT_WORKSPACE_CLIENT) $(TOPLEVEL_MGMT_CLIENT) $(LAYOUT_CLIENT)
OBJS = $(SRCS:.c=.o)

TARGET = jtlnb

all: $(BUILD_DIR) $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Generate protocol code
$(LAYER_SHELL_CLIENT) $(LAYER_SHELL_HEADER): $(LAYER_SHELL_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(LAYER_SHELL_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(LAYER_SHELL_CLIENT)

$(XDG_SHELL_CLIENT) $(XDG_SHELL_HEADER): $(XDG_SHELL_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(XDG_SHELL_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(XDG_SHELL_CLIENT)

$(CURSOR_SHAPE_CLIENT) $(CURSOR_SHAPE_HEADER): $(CURSOR_SHAPE_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(CURSOR_SHAPE_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(CURSOR_SHAPE_CLIENT)

$(TABLET_V2_CLIENT) $(TABLET_V2_HEADER): $(TABLET_V2_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(TABLET_V2_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(TABLET_V2_CLIENT)

$(EXT_WORKSPACE_CLIENT) $(EXT_WORKSPACE_HEADER): $(EXT_WORKSPACE_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(EXT_WORKSPACE_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(EXT_WORKSPACE_CLIENT)

$(TOPLEVEL_MGMT_CLIENT) $(TOPLEVEL_MGMT_HEADER): $(TOPLEVEL_MGMT_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(TOPLEVEL_MGMT_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(TOPLEVEL_MGMT_CLIENT)

$(LAYOUT_CLIENT) $(LAYOUT_HEADER): $(LAYOUT_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $(LAYOUT_HEADER)
	$(WAYLAND_SCANNER) private-code $< $(LAYOUT_CLIENT)

# Build protocol objects
$(BUILD_DIR)/wlr-layer-shell-unstable-v1-client-protocol.o: $(BUILD_DIR)/wlr-layer-shell-unstable-v1-client-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

$(BUILD_DIR)/xdg-shell-protocol.o: $(BUILD_DIR)/xdg-shell-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

$(BUILD_DIR)/cursor-shape-v1-protocol.o: $(BUILD_DIR)/cursor-shape-v1-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

$(BUILD_DIR)/tablet-v2-protocol.o: $(BUILD_DIR)/tablet-v2-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

$(BUILD_DIR)/ext-workspace-v1-protocol.o: $(BUILD_DIR)/ext-workspace-v1-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

$(BUILD_DIR)/dwl-layout-v1-protocol.o: $(BUILD_DIR)/dwl-layout-v1-protocol.c
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c $< -o $@

# Main source
jtlnb.o: jtlnb.c config.h $(BUILD_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h $(BUILD_DIR)/xdg-shell-client-protocol.h $(BUILD_DIR)/cursor-shape-v1-client-protocol.h $(BUILD_DIR)/ext-workspace-v1-client-protocol.h $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h $(BUILD_DIR)/dwl-layout-v1-client-protocol.h
	$(CC) $(CFLAGS) -I$(BUILD_DIR) -c jtlnb.c -o jtlnb.o

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET) $(LDFLAGS)

install: $(TARGET)
	install -Dm755 $(TARGET) /usr/local/bin/$(TARGET)

uninstall:
	rm -f /usr/local/bin/$(TARGET)

clean:
	rm -rf $(BUILD_DIR) $(OBJS) $(TARGET)

.PHONY: all clean install uninstall
