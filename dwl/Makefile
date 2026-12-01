.POSIX:
.SUFFIXES:

include config.mk

all: dwl

AMALG = amalgamate.py
SCAN  = scan.py

# Every vendored wlroots input that affects the generated amalgamation.
WLR_SRCS = $(shell find wlroots -type f \( -name '*.c' -o -name '*.h' -o -name '*.xml' -o -name '*.sh' \) 2>/dev/null)

# clang-tidy auto-fix pass run on wlroots.c right after it is regenerated
TIDY        = clang-tidy
TIDY_CHECKS = -*,bugprone-macro-parentheses,bugprone-macro-repeated-side-effects,performance-type-promotion-in-math-fn,readability-inconsistent-declaration-parameter-name

define tidy_wlroots
	@if [ -n "$(TIDY)" ] && command -v $(TIDY) >/dev/null 2>&1; then \
		echo "clang-tidy: auto-fixing wlroots.c"; \
		$(TIDY) -quiet -fix -checks='$(TIDY_CHECKS)' \
			--header-filter='a^' wlroots.c -- \
			$(CFLAGS) || exit 1; \
	else \
		echo "clang-tidy not found; skipping wlroots.c auto-fix pass"; \
	fi
endef

PKGS = wayland-server wayland-client xkbcommon libinput pixman-1 libdrm egl gbm glesv2 \
       lcms2 libudev libseat libdisplay-info libliftoff \
       cairo pangocairo pango harfbuzz glib-2.0

# XCB is only needed by the XWayland and X11 backend paths.
ifneq ($(XWAYLAND)$(X11_BACKEND),)
PKGS += xcb xcb-dri3 xcb-present xcb-render xcb-renderutil xcb-shm xcb-xfixes \
        xcb-xinput xcb-composite xcb-ewmh xcb-icccm xcb-res xcb-shape
endif

XLIBS ?=
ifneq ($(XWAYLAND),)
XLIBS += xcb xcb-icccm
endif

PKGS += $(XLIBS)

CFLAGS += $(XWAYLAND) $(X11_BACKEND) $(VULKAN) $(WORKSPACES) $(shell $(PKG_CONFIG) --cflags $(PKGS)) \
	-I. -Iamalgamate-build/include -Iamalgamate-build/protocol -Iwlroots/include -Iprotocols \
	-Ibuild/proto \
	-DVERSION=\"$(VERSION)\" $(CPPFLAGS)

LDFLAGS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm -Wl,--gc-sections

WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS = `$(PKG_CONFIG) --variable=pkgdatadir wayland-protocols`

PROTO_DIR = protocols
PROTO_GEN_DIR = build/proto

# Protocols needed by dwl
PROTO_XMLS = $(PROTO_DIR)/wlr-layer-shell-unstable-v1.xml
PROTO_SRCS = $(PROTO_GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.c
PROTO_HDRS = $(PROTO_GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.h

LAYOUT_XML = $(PROTO_DIR)/dwl-layout-v1.xml
LAYOUT_SRC = $(PROTO_GEN_DIR)/dwl-layout-v1-protocol.c
LAYOUT_HDR = $(PROTO_GEN_DIR)/dwl-layout-v1-protocol.h

# Also generate standard protocol headers that dwl expects
cursor-shape-v1-protocol.h:
	$(WAYLAND_SCANNER) enum-header \
		$(WAYLAND_PROTOCOLS)/staging/cursor-shape/cursor-shape-v1.xml $@

ext-image-copy-capture-v1-protocol.h:
	$(WAYLAND_SCANNER) enum-header \
		$(WAYLAND_PROTOCOLS)/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml $@

pointer-constraints-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) enum-header \
		$(WAYLAND_PROTOCOLS)/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml $@

wlr-layer-shell-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header \
		$(PROTO_DIR)/wlr-layer-shell-unstable-v1.xml $@

xdg-shell-protocol.h:
	$(WAYLAND_SCANNER) server-header \
		$(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@

amalgamate:
	python3 $(AMALG)
	$(tidy_wlroots)

tidy-wlroots: wlroots.c
	$(tidy_wlroots)

wlroots.c: dwl.c config.mk $(AMALG) $(SCAN) $(WLR_SRCS)
	python3 $(AMALG)
	$(tidy_wlroots)

$(PROTO_GEN_DIR)/%-protocol.c: $(PROTO_DIR)/%.xml
	@mkdir -p $(PROTO_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(PROTO_GEN_DIR)/%-protocol.h: $(PROTO_DIR)/%.xml
	@mkdir -p $(PROTO_GEN_DIR)
	$(WAYLAND_SCANNER) server-header $< $@

build/dwl.o: dwl.c wlroots.c config.mk client.h config.h util.h \
	cursor-shape-v1-protocol.h ext-image-copy-capture-v1-protocol.h \
	pointer-constraints-unstable-v1-protocol.h wlr-layer-shell-unstable-v1-protocol.h \
	xdg-shell-protocol.h $(PROTO_HDRS) $(LAYOUT_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -c -o $@ dwl.c

dwl: wlroots.c $(PROTO_SRCS) $(PROTO_HDRS) cursor-shape-v1-protocol.h \
	ext-image-copy-capture-v1-protocol.h pointer-constraints-unstable-v1-protocol.h \
	wlr-layer-shell-unstable-v1-protocol.h xdg-shell-protocol.h \
	$(LAYOUT_SRC) $(LAYOUT_HDR) dwl.c build/dwl.o
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -o $@ build/dwl.o $(LAYOUT_SRC) $(LDFLAGS) $(LDLIBS)

config.h:
	cp config.def.h $@

clean:
	rm -f dwl *.o *-protocol.h wlroots.c
	rm -rf build amalgamate-build

dist: clean
	mkdir -p dwl-$(VERSION)
	cp -R LICENSE* Makefile CHANGELOG.md README.md client.h config.def.h \
		config.mk protocols dwl.1 dwl.c util.h dwl.desktop \
		dwl-$(VERSION)
	tar -caf dwl-$(VERSION).tar.gz dwl-$(VERSION)
	rm -rf dwl-$(VERSION)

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

.PHONY: all clean dist install uninstall amalgamate tidy-wlroots
