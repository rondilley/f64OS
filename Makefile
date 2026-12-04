SRCDIR	:= $(shell pwd)
S_EXT	:= nasm
S_EXT2  := f
SOURCES_NASM := $(shell find $(SRCDIR) -name "*.$(S_EXT)")
SOURCES_FS := $(shell find $(SRCDIR) -name "*.$(S_EXT2)")
.PHONY: clean doom llm linux
all: doom llm linux os.bin

# DOOM is optional: if doom.bin does not build, os.bin is still made.
doom:
	-$(MAKE) -C doom

# Bare-metal LLM is optional: if llm.bin does not build, os.bin is still made.
llm:
	-$(MAKE) -C llm

# Bare-metal RISC-V Linux emulator is optional: if linux.bin does not build, os.bin is still made.
linux:
	-$(MAKE) -C linux

os.bin: $(SOURCES_ASM) $(SOURCES_NASM) $(SOURCES_FS) $(wildcard disk_files/doom/doom.bin) $(wildcard disk_files/llm/llm.bin) $(wildcard disk_files/linux/linux.bin) Makefile
	./bootfile_extract.py
	./strip_forth_comments.py > kernel/f64_stripped.f
	nasm -fbin os.nasm -o os.bin
	./bootfile_extend.py

clean:
	rm -f *.bin
	-$(MAKE) -C doom clean
	-$(MAKE) -C llm clean
	-$(MAKE) -C linux clean
