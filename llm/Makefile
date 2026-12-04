# Build the f64OS Bare-Metal Llama2 Transformer engine (llm.bin).
#
# Output: ../disk_files/llm/llm.bin, loaded by llm.f at 0x1000000.

CC      ?= gcc
LD      ?= ld
OBJCOPY ?= objcopy

ifeq ($(origin CC),default)
  CC := gcc
endif

MACHINE := $(shell $(CC) -dumpmachine)
GCCINC  := $(shell $(CC) -print-file-name=include)
CYGPATH := $(wildcard $(dir $(shell which $(CC) 2>/dev/null))cygpath*)
ifneq (,$(CYGPATH))
  GCCINC := $(shell "$(firstword $(CYGPATH))" -m "$(GCCINC)")
endif

CFLAGS := -O3 -std=gnu99 -ffreestanding -nostdinc -isystem $(GCCINC) \
          -msse2 -mno-red-zone -fno-pic -fno-pie -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fno-unwind-tables \
          -Wall -Wextra -Wno-unused-parameter

ifneq (,$(findstring msys,$(MACHINE))$(findstring cygwin,$(MACHINE))$(findstring mingw,$(MACHINE)))
  CFLAGS   += -mno-stack-arg-probe -U__CYGWIN__ -U__MSYS__ -U_WIN32 -U_WIN64 -U__MINGW32__ -U__MINGW64__
  LDSCRIPT := link-pe.ld
  LDFLAGS  := -m i386pep --image-base=0
else
  LDSCRIPT := link-elf.ld
  LDFLAGS  := -m elf_x86_64 -z noexecstack --no-relax
endif

OBJDIR := build
OUT    := ../disk_files/llm/llm.bin

.PHONY: all clean
all: $(OUT)

$(OUT): $(OBJDIR)/llm.exe | ../disk_files/llm
	$(OBJCOPY) -O binary $< $@
	@echo "llm.bin: $$(wc -c < $@) bytes"

$(OBJDIR)/llm.exe: $(OBJDIR)/llm.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -nostdlib -o $@ $(OBJDIR)/llm.o -Map=$(OBJDIR)/llm.map

$(OBJDIR)/llm.o: llm.c Makefile | $(OBJDIR)
	@echo "  CC $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR):
	mkdir -p $(OBJDIR)

../disk_files/llm:
	mkdir -p ../disk_files/llm

clean:
	rm -rf $(OBJDIR) $(OUT)
