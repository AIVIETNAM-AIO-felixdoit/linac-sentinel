# LINAC Sentinel - QNX 8.0 build. Source qnxsdp-env.sh first.
#   make            build for x86_64 (QEMU)
#   make ARCH=aarch64le   build for Raspberry Pi 4/5
ARCH    ?= x86_64
CC       = qcc -Vgcc_nto$(ARCH)
CFLAGS   = -O2 -Wall -Wextra -Wno-unused-parameter -Iinclude -std=gnu11
LDLIBS_bridge = -lsocket
OUT      = build/$(ARCH)
PROGS    = interlockd turntable dosimetry linacfs legacyd bridge

all: $(addprefix $(OUT)/,$(PROGS))

$(OUT)/%: src/%.c include/linac.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS_$*)

$(OUT):
	mkdir -p $@

clean:
	rm -rf build

.PHONY: all clean
