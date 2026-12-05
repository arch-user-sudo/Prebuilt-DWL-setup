.POSIX:
.SUFFIXES:

include config.mk

all: dwl

BUILD       = build
PROTO_DIR   = protocols
PROTO_BUILD = $(BUILD)/protocols

PKGS = wayland-server wayland-client xkbcommon libinput pixman-1 libdrm egl gbm glesv2 \
       lcms2 libudev libseat libdisplay-info libliftoff \
       cairo pangocairo pango harfbuzz glib-2.0

# XCB is only needed by the XWayland and X11 backend paths.
ifneq ($(XWAYLAND)$(X11_BACKEND),)
PKGS += xcb xcb-dri3 xcb-present xcb-render xcb-renderutil xcb-shm xcb-xfixes \
        xcb-xinput xcb-composite xcb-ewmh xcb-icccm xcb-res xcb-shape
endif

# Vulkan is only needed by the Vulkan renderer.
ifneq ($(VULKAN),)
PKGS += vulkan
endif

PKG_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PKGS))
PKG_LIBS   = $(shell $(PKG_CONFIG) --libs $(PKGS))

CFLAGS_ALL = $(CFLAGS) $(CPPFLAGS) $(PKG_CFLAGS) \
             $(XWAYLAND) $(X11_BACKEND) $(VULKAN) $(WORKSPACES) \
             -I. -I$(PROTO_BUILD) -DVERSION=\"$(VERSION)\"

LDFLAGS_ALL = $(LDFLAGS) $(PKG_LIBS) -lm

WAYLAND_SCANNER  ?= wayland-scanner
WAYLAND_PROTOCOLS = $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)

PROTO_SRC = $(PROTO_BUILD)/dwl-layout-v1-protocol.c
PROTO_HDR = $(PROTO_BUILD)/dwl-layout-v1-protocol.h
XDG_HDR   = $(PROTO_BUILD)/xdg-shell-protocol.h

DWL_DEPS = dwl.c wlroots.c compat/wlr_output_swapchain_manager.c config.mk \
           client.h config.h util.h $(PROTO_HDR) $(XDG_HDR)

dwl: $(BUILD)/dwl.o $(BUILD)/dwl-layout-v1-protocol.o
	$(CC) $(CFLAGS_ALL) -o $@ $(BUILD)/dwl.o $(BUILD)/dwl-layout-v1-protocol.o $(LDFLAGS_ALL)

$(BUILD)/dwl.o: $(DWL_DEPS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_ALL) -Wall -Wextra -Wno-unused-parameter -c -o $@ dwl.c

$(BUILD)/dwl-layout-v1-protocol.o: $(PROTO_SRC) $(PROTO_HDR)
	$(CC) $(CFLAGS_ALL) -c -o $@ $(PROTO_SRC)

$(PROTO_BUILD)/%-protocol.c: $(PROTO_DIR)/%.xml
	@mkdir -p $(PROTO_BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(PROTO_BUILD)/%-protocol.h: $(PROTO_DIR)/%.xml
	@mkdir -p $(PROTO_BUILD)
	$(WAYLAND_SCANNER) server-header $< $@

$(XDG_HDR): $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(PROTO_BUILD)
	$(WAYLAND_SCANNER) server-header $< $@

config.h:
	cp config.def.h $@

clean:
	rm -f dwl
	rm -rf $(BUILD)

install: dwl
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	rm -f $(DESTDIR)$(PREFIX)/bin/dwl
	cp -f dwl $(DESTDIR)$(PREFIX)/bin
	chmod 755 $(DESTDIR)$(PREFIX)/bin/dwl
	mkdir -p $(DESTDIR)$(MANDIR)/man1
	cp -f dwl.1 $(DESTDIR)$(MANDIR)/man1
	chmod 644 $(DESTDIR)$(MANDIR)/man1/dwl.1
	mkdir -p $(DESTDIR)$(DATADIR)/wayland-sessions
	cp -f dwl.desktop $(DESTDIR)$(DATADIR)/wayland-sessions/dwl.desktop
	chmod 644 $(DESTDIR)$(DATADIR)/wayland-sessions/dwl.desktop

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/dwl $(DESTDIR)$(MANDIR)/man1/dwl.1 \
		$(DESTDIR)$(DATADIR)/wayland-sessions/dwl.desktop

.PHONY: all clean install uninstall
