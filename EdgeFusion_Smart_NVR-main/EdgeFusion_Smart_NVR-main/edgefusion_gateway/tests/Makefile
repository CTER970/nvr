# EF-REC-01 模块测试的构建文件: 只编测试程序, 不参与网关本体的构建 (网关的 Makefile 只收 src/*.c)
# 在 edgefusion_gateway 目录下: source toolchain.env && make -C tests
# 产物是 tests/build/test_recorder_session, 推到板子上运行
# 编译选项、sysroot 和 FFmpeg 库的链接方式照抄上一级目录的 Makefile, 那边改了这里要跟着改

CC       ?= arm-buildroot-linux-gnueabihf-gcc
SYSROOT  ?= $(shell arm-buildroot-linux-gnueabihf-gcc -print-sysroot)
SRC_DIR  := ../src

CFLAGS  := -O2 -g -Wall -Wextra -std=gnu11 \
           -D_GNU_SOURCE -D_POSIX_C_SOURCE=200809L \
           --sysroot=$(SYSROOT) \
           -I$(SYSROOT)/usr/include \
           -I$(SRC_DIR)
CFLAGS  += -D__STDC_CONSTANT_MACROS -D__STDC_LIMIT_MACROS

LDFLAGS := --sysroot=$(SYSROOT) \
           -L$(SYSROOT)/usr/lib \
           -Wl,-rpath-link,$(SYSROOT)/usr/lib \
           -Wl,-rpath,/usr/lib

# 测试只用到录像器: 录像器本身只依赖 FFmpeg 的封装库和编码参数结构, 日志用到 pthread
LIBS := -lavformat -lavcodec -lavutil -lpthread -lm

BUILD  := build
TARGET := $(BUILD)/test_recorder_session
OBJS   := $(BUILD)/test_recorder_session.o $(BUILD)/recorder.o $(BUILD)/log.o

.PHONY: all clean

all: $(TARGET)

# 测试程序自己的源文件在 tests 目录下
$(BUILD)/test_recorder_session.o: test_recorder_session.c $(wildcard $(SRC_DIR)/recorder.h) | $(BUILD)
	@echo "  CC $<"
	@$(CC) $(CFLAGS) -c $< -o $@

# 被测的 recorder.c、log.c 在 src 目录下, 直接编进来 (不改它们)
$(BUILD)/%.o: $(SRC_DIR)/%.c $(wildcard $(SRC_DIR)/*.h) | $(BUILD)
	@echo "  CC $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(TARGET): $(OBJS)
	@echo "  LD $@"
	@$(CC) $(OBJS) -o $@ $(LDFLAGS) $(LIBS)

$(BUILD):
	@mkdir -p $@

clean:
	@rm -rf $(BUILD)
