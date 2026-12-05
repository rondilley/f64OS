# Build the f64OS Atari 800/XL/XE emulator (atari.bin) with NASM.
#
# Output: ../disk_files/atari/atari.bin, loaded by atari.f at 0x1000000.
# The emulator is x86-64 assembly only. It needs no C compiler.

NASM ?= nasm
OUT  := ../disk_files/atari/atari.bin
SRC  := atari.nasm platform.inc cpu.inc mem.inc antic.inc pokey.inc sio.inc \
        machine.inc palette.inc

.PHONY: all clean
all: $(OUT)

$(OUT): $(SRC) Makefile
	mkdir -p build ../disk_files/atari
	$(NASM) -f bin -o $@ -l build/atari.lst atari.nasm
	@echo "atari.bin: $$(wc -c < $@) bytes"

clean:
	rm -f $(OUT) build/atari.lst
