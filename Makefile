# Build the portable SDK tools into bin/.
#   make            bin/pdc bin/pdutil bin/pdconv
#   make clean
#
# Games and the examples look up this checkout as a Playdate SDK root.
# C_API/ and CoreLibs/ are symlinks onto include/, src/buildsupport/, and src/lua/.
#   export PLAYDATE_SDK_PATH=/path/to/open-playdate-sdk
#   make -C "examples/c/Hello World"
#   make examples     Hello World .pdx and a CoreLibs Lua .pdx

CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2 -D_GNU_SOURCE
CPPFLAGS ?=
LDFLAGS ?=
PNG_LIBS = -lpng -lz -lm

BIN   = bin
BUILD = build

INCLUDES = -Isrc/pdc -Isrc/pdconv -Ithird_party/lua

PDC_SRCS = src/pdc/pdc.c src/pdc/bytecode.c src/pdc/image.c \
           src/pdc/assets.c src/pdc/buf.c
PDCONV_SRCS = src/pdconv/pdconv.c src/pdconv/formats.c \
              src/pdc/image.c src/pdc/assets.c src/pdc/buf.c
PDUTIL_SRCS = src/pdutil/pdutil.c

PDC_OBJS    = $(patsubst src/%.c,$(BUILD)/%.o,$(PDC_SRCS))
PDCONV_OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(PDCONV_SRCS))
PDUTIL_OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(PDUTIL_SRCS))

LUA_A = third_party/lua/liblua.a

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

.PHONY: all clean lua examples

all: $(BIN)/pdc $(BIN)/pdutil $(BIN)/pdconv

# Device ELF, simulator shared library, and pdc package for two sample games.
examples: $(BIN)/pdc
	$(MAKE) -C "$(ROOT)/examples/c/Hello World" PLAYDATE_SDK_PATH="$(ROOT)"
	$(ROOT)/$(BIN)/pdc -sdkpath "$(ROOT)" \
		"$(ROOT)/examples/lua/ControllerTest/Source" \
		"$(ROOT)/examples/lua/ControllerTest/ControllerTest.pdx"

$(BIN)/pdc: $(PDC_OBJS) $(LUA_A)
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) -o $@ $(PDC_OBJS) $(LUA_A) $(PNG_LIBS) -ldl

$(BIN)/pdconv: $(PDCONV_OBJS)
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) -o $@ $(PDCONV_OBJS) $(PNG_LIBS)

$(BIN)/pdutil: $(PDUTIL_OBJS)
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) -o $@ $(PDUTIL_OBJS)

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(INCLUDES) -c -o $@ $<

# Lua's own makefile is incremental. Re-entering it keeps liblua.a's
# timestamp unchanged when nothing rebuilt, so pdc is not relinked.
$(LUA_A): FORCE
	$(MAKE) -C third_party/lua linux-noreadline

FORCE:

clean:
	rm -rf $(BIN) $(BUILD)
	$(MAKE) -C third_party/lua clean
