CC ?= cc
AR ?= ar
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
CPPFLAGS ?=

ENABLE_RSP ?= 1
NO_STDIO ?= 0
BUILD_DIR := build

CORE_SRCS := \
    src/core/decoder.c \
    src/core/module.c \
    src/core/interpreter.c \
    src/core/debug_info.c \
    src/core/debug_line.c

PAL_SRCS := src/pal/pal_posix.c
RSP_SRCS := \
    src/debug_rsp/rsp_server.c \
    src/debug_rsp/target_desc.c

LIB_SRCS := $(CORE_SRCS) $(PAL_SRCS)
ifeq ($(ENABLE_RSP),1)
CPPFLAGS += -DWASMINE_ENABLE_RSP
LIB_SRCS += $(RSP_SRCS)
endif

ifeq ($(NO_STDIO),1)
CPPFLAGS += -DWASMINE_NO_STDIO
endif

CPPFLAGS += -Iinclude -Isrc/core -Isrc/pal -Isrc/debug_rsp

LIB_OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(LIB_SRCS))
CLI_OBJ := $(BUILD_DIR)/src/cli/main.o
LIB_OUT := $(BUILD_DIR)/libwasmine.a
BIN_OUT := $(BUILD_DIR)/wasmine

.PHONY: all clean

all: $(BIN_OUT)

$(LIB_OUT): $(LIB_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(BIN_OUT): $(CLI_OBJ) $(LIB_OUT)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $(CLI_OBJ) $(LIB_OUT)

$(BUILD_DIR)/%.o: %.c include/wasmine.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
