_VERSION = 0.10-dev
VERSION  = $(shell git describe --tags --dirty 2>/dev/null || echo $(_VERSION))

PKG_CONFIG ?= pkg-config

# paths
PREFIX  ?= /usr/local
MANDIR  ?= $(PREFIX)/share/man
DATADIR ?= $(PREFIX)/share

CFLAGS = -O2 -march=native -mtune=native -pipe \
         -fno-plt -fomit-frame-pointer \
         -fstack-protector-strong -D_FORTIFY_SOURCE=2 \
         -ffunction-sections -fdata-sections -flto \
         -DWLR_USE_UNSTABLE -g0

LDFLAGS = -Wl,--gc-sections

# Uncomment to build XWayland support.
#XWAYLAND = -DXWAYLAND

# Uncomment to build the X11 backend into wlroots.
#X11_BACKEND = -DX11_BACKEND

# Uncomment to build the Vulkan renderer into wlroots.
#VULKAN = -DVULKAN

# Uncomment to enable the workspaces (ext-workspace-v1) protocol.
WORKSPACES = -DWORKSPACES

# dwl itself only uses C99 features, but wlroots' headers use anonymous
# unions (C11).  Use cc rather than make's POSIX default of c99, which would
# force -std=c99 and warn about the anonymous unions.
CC = cc
