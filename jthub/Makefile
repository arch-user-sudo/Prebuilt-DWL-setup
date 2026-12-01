# jthub - dwl-styled Makefile

VERSION = 0.1

# paths
PREFIX   ?= /usr/local
BINDIR   ?= $(PREFIX)/bin
MANDIR   ?= $(PREFIX)/share/man/man1

# tooling
CC       ?= cc
SCANNER   = wayland-scanner
PKGCONF   = pkg-config

# flags
CFLAGS   := -std=c99 -Os -Wall -Wextra -Wpedantic \
            $(shell $(PKGCONF) --cflags wayland-client cairo) \
            -I. -Isrc -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
LDFLAGS  :=
LDLIBS   := $(shell $(PKGCONF) --libs wayland-client cairo) -lm

# protocol
WLR_XML   = protocols/wlr-layer-shell-unstable-v1.xml
XDG_XML   = $(shell $(PKGCONF) --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
BUILD     = build

# source lists
PROTOSRC  = build/wlr-layer-shell-protocol.c
PROTO_OBJS= build/wlr-layer-shell-protocol.o build/xdg-shell-protocol.o
CORE_SRCS = src/hud.c src/ui.c src/modules/clock.c src/modules/date.c \
            src/modules/cpu.c src/modules/memory.c
CORE_OBJS = $(CORE_SRCS:.c=.o) $(PROTO_OBJS)

MAIN      = jthub
TESTDRAW  = build/testdraw
CORE_HDRS = src/core.h src/ui.h src/hud.h

all: config.h $(BUILD)/wlr-layer-shell-client-protocol.h $(MAIN)

# dwl-style: first build copies config.def.h -> config.h if absent
config.h: config.def.h
	cp $< $@

# wayland protocol codegen
$(BUILD)/wlr-layer-shell-client-protocol.h: $(WLR_XML) | $(BUILD)
	$(SCANNER) client-header < $< > $@

$(BUILD)/wlr-layer-shell-protocol.c: $(WLR_XML) | $(BUILD)
	$(SCANNER) private-code < $< > $@

$(BUILD)/wlr-layer-shell-protocol.o: $(BUILD)/wlr-layer-shell-protocol.c $(BUILD)/wlr-layer-shell-client-protocol.h
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/xdg-shell-protocol.c: | $(BUILD)
	$(SCANNER) private-code < $(XDG_XML) > $@

$(BUILD)/xdg-shell-protocol.o: $(BUILD)/xdg-shell-protocol.c
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

# ---------- targets ----------
$(MAIN): src/main.o $(CORE_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# headless render test (no compositor needed)
$(TESTDRAW): test_draw.c $(CORE_OBJS) config.h $(CORE_HDRS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ test_draw.c $(CORE_OBJS) $(LDLIBS)

testdraw: $(TESTDRAW)
	./$(TESTDRAW)

# ---------- dependency file for config.h ----------
# (config.def.h is copied into config.h, and the header deps below keep
# object files honest when the public structs in core.h/ui.h change.)
src/main.o: config.h $(CORE_HDRS)
src/hud.o: config.h $(CORE_HDRS) $(BUILD)/wlr-layer-shell-client-protocol.h
src/ui.o: config.h $(CORE_HDRS)
$(BUILD)/wlr-layer-shell-protocol.o: $(BUILD)/wlr-layer-shell-client-protocol.h
src/modules/clock.o: config.h $(CORE_HDRS)
src/modules/date.o: config.h $(CORE_HDRS)
src/modules/cpu.o: config.h $(CORE_HDRS)
src/modules/memory.o: config.h $(CORE_HDRS)

clean:
	rm -f $(CORE_OBJS) src/main.o $(MAIN) $(TESTDRAW)

distclean: clean
	rm -rf $(BUILD) config.h

install: all
	mkdir -p $(DESTDIR)$(BINDIR)
	install -m755 $(MAIN) $(DESTDIR)$(BINDIR)/$(MAIN)
	mkdir -p $(DESTDIR)$(MANDIR)
	install -m644 $(MAIN).1 $(DESTDIR)$(MANDIR)/$(MAIN).1

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(MAIN)
	rm -f $(DESTDIR)$(MANDIR)/$(MAIN).1

.PHONY: all clean distclean install uninstall testdraw
