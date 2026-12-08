# Minimal library-only Makefile for OpenAVX (low-resource / embedded / Termux).
# Builds only libopenavx.so.1 and libopenavx.a with zero CLI, test, or benchmark binaries.
# For full builds, tools, and CTest suites, use CMake (CMakeLists.txt).

CROSS_COMPILE ?=
CC ?= $(CROSS_COMPILE)cc
AR ?= $(CROSS_COMPILE)ar

UNAME_S := $(shell uname -s)
UNAME_O := $(shell uname -o 2>/dev/null)
UNAME_M := $(shell uname -m)

ifeq ($(UNAME_O),Android)
    LIBS ?= -lm -ldl
else ifeq ($(findstring BSD,$(UNAME_S)),BSD)
    LIBS ?= -lpthread -lm
else ifeq ($(UNAME_S),DragonFly)
    LIBS ?= -lpthread -lm
else ifeq ($(UNAME_S),Darwin)
    LIBS ?= -lpthread -lm
else
    LIBS ?= -lpthread -lm -ldl
endif

ifeq ($(findstring arm,$(UNAME_M)),arm)
    ifeq ($(findstring aarch64,$(UNAME_M)),)
        ARM_NEON_FLAGS ?= -mfpu=neon -mfloat-abi=hard
    endif
endif

CFLAGS ?= -std=c99 -D_POSIX_C_SOURCE=200809L -DOPENAVX_EXPORTS -Os -Wall -Wextra -fPIC \
          -Iinclude -Isrc -Ithird-party/monocypher \
          -Ithird-party/pipewire/pipewire-0.3 -Ithird-party/pipewire/spa-0.2 -Iinclude/compat $(ARM_NEON_FLAGS)

ifeq ($(UNAME_S),Darwin)
    LDFLAGS ?= -dynamiclib -install_name @rpath/libopenavx.1.dylib
    SHARED_EXT := dylib
else
    LDFLAGS ?= -shared -Wl,-soname,libopenavx.so.1 -Wl,--version-script=openavx.map
    SHARED_EXT := so.1
endif

PREFIX ?= /usr/local
EXEC_PREFIX ?= $(PREFIX)
LIBDIR ?= $(EXEC_PREFIX)/lib
INCDIR ?= $(PREFIX)/include
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
VERSION ?= 1.0.0

BUILD_DIR ?= build
OBJ_DIR := $(BUILD_DIR)/obj

SRCS = \
	src/avx_instance.c \
	src/avx_find.c \
	src/avx_send.c \
	src/avx_send_client.c \
	src/avx_send_profiles.c \
	src/avx_send_aux.c \
	src/avx_recv.c \
	src/avx_socket.c \
	src/avx_video_codec.c \
	src/avx_video_v4l2.c \
	src/avx_video_avcodec.c \
	src/avx_video_mf.c \
	src/avx_video_vt.c \
	src/avx_speedhq.c \
	src/avx_fec.c \
	src/avx_rate_control.c \
	third-party/monocypher/monocypher.c \
	src/avx_crypto.c \
	src/avx_udp.c \
	src/avx_v4l2_sink.c \
	src/avx_pipewire_sink.c \
	src/avx_virtcam_ipc.c \
	src/avx_dshow_sink.c \
	src/avx_dal_sink.c \
	src/avx_discovery_server.c \
	src/avx_color.c \
	src/avx_routing.c \
	src/avx_simd.c \
	src/avx_audio.c \
	src/avx_audio_codec.c \
	src/avx_rtsp.c \
	src/avx_onvif.c \
	src/avx_web.c \
	src/avx_hdr.c \
	src/avx_utilities.c \
	src/avx_framesync.c \
	src/avx_recv_ex.c \
	src/avx_config.c \
	src/avx_wire.c \
	src/avx_log.c \
	src/oavx_pipeline.c

OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(SRCS))
SHARED_TARGET := $(BUILD_DIR)/libopenavx.$(SHARED_EXT)
STATIC_TARGET := $(BUILD_DIR)/libopenavx.a
PC_TARGET := $(BUILD_DIR)/openavx.pc

all: $(SHARED_TARGET) $(STATIC_TARGET) $(PC_TARGET)

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(SHARED_TARGET): $(OBJS) openavx.map
	@mkdir -p $(BUILD_DIR)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBS)
ifeq ($(UNAME_S),Darwin)
	@ln -sf libopenavx.dylib $(BUILD_DIR)/libopenavx.1.dylib
else
	@ln -sf libopenavx.so.1 $(BUILD_DIR)/libopenavx.so
endif

$(STATIC_TARGET): $(OBJS)
	@mkdir -p $(BUILD_DIR)
	$(AR) rcs $@ $(OBJS)

$(PC_TARGET): openavx.pc.in
	@mkdir -p $(BUILD_DIR)
	@sed -e 's|@PREFIX@|$(PREFIX)|g' \
	     -e 's|@LIBDIR@|$(LIBDIR)|g' \
	     -e 's|@INCDIR@|$(INCDIR)|g' \
	     -e 's|@VERSION@|$(VERSION)|g' \
	     $< > $@

install: all
	@install -d $(DESTDIR)$(LIBDIR) $(DESTDIR)$(INCDIR) $(DESTDIR)$(PKGCONFIGDIR)
	@install -m 755 $(SHARED_TARGET) $(DESTDIR)$(LIBDIR)/
ifeq ($(UNAME_S),Darwin)
	@ln -sf libopenavx.dylib $(DESTDIR)$(LIBDIR)/libopenavx.1.dylib
else
	@ln -sf libopenavx.so.1 $(DESTDIR)$(LIBDIR)/libopenavx.so
endif
	@install -m 644 $(STATIC_TARGET) $(DESTDIR)$(LIBDIR)/
	@install -m 644 include/openavx.h include/openavx.hpp include/avx_color.h \
	                include/avx_routing.h include/avx_simd.h include/avx_audio.h \
	                include/avx_rtsp.h include/avx_hdr.h include/avx_config.h \
	                include/avx_platform.h $(DESTDIR)$(INCDIR)/
	@install -m 644 $(PC_TARGET) $(DESTDIR)$(PKGCONFIGDIR)/openavx.pc

uninstall:
	@rm -f $(DESTDIR)$(LIBDIR)/libopenavx.so.1 $(DESTDIR)$(LIBDIR)/libopenavx.so \
	       $(DESTDIR)$(LIBDIR)/libopenavx.dylib $(DESTDIR)$(LIBDIR)/libopenavx.1.dylib \
	       $(DESTDIR)$(LIBDIR)/libopenavx.a \
	       $(DESTDIR)$(PKGCONFIGDIR)/openavx.pc
	@rm -f $(DESTDIR)$(INCDIR)/openavx.h $(DESTDIR)$(INCDIR)/openavx.hpp \
	       $(DESTDIR)$(INCDIR)/avx_color.h $(DESTDIR)$(INCDIR)/avx_routing.h \
	       $(DESTDIR)$(INCDIR)/avx_simd.h $(DESTDIR)$(INCDIR)/avx_audio.h \
	       $(DESTDIR)$(INCDIR)/avx_rtsp.h $(DESTDIR)$(INCDIR)/avx_hdr.h \
	       $(DESTDIR)$(INCDIR)/avx_config.h $(DESTDIR)$(INCDIR)/avx_platform.h

clean:
	@rm -rf $(OBJ_DIR) $(SHARED_TARGET) $(BUILD_DIR)/libopenavx.so $(BUILD_DIR)/libopenavx.1.dylib $(STATIC_TARGET) $(PC_TARGET)

.PHONY: all install uninstall clean
