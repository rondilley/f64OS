# Build the f64OS RISC-V Linux emulator (linux.bin, powered by mini-rv32ima).
#
# Output: ../disk_files/linux/linux.bin, loaded by linux.f at 0x1000000.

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
          -mno-red-zone -fno-pic -fno-pie -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fno-unwind-tables \
          -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-variable

ifneq (,$(findstring msys,$(MACHINE))$(findstring cygwin,$(MACHINE))$(findstring mingw,$(MACHINE)))
  CFLAGS   += -mno-stack-arg-probe -U__CYGWIN__ -U__MSYS__ -U_WIN32 -U_WIN64 -U__MINGW32__ -U__MINGW64__
  LDSCRIPT := link-pe.ld
  LDFLAGS  := -m i386pep --image-base=0
else
  LDSCRIPT := link-elf.ld
  LDFLAGS  := -m elf_x86_64 -z noexecstack --no-relax
endif

OBJDIR := build
OUT    := ../disk_files/linux/linux.bin

.PHONY: all clean
all: $(OUT)

$(OUT): $(OBJDIR)/linux.exe | ../disk_files/linux
	$(OBJCOPY) -O binary $< $@
	@echo "linux.bin: $$(wc -c < $@) bytes"

$(OBJDIR)/linux.exe: $(OBJDIR)/linux.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -nostdlib -o $@ $(OBJDIR)/linux.o -Map=$(OBJDIR)/linux.map

$(OBJDIR)/linux.o: linux.c mini-rv32ima.h default64mbdtc.h Makefile | $(OBJDIR)
	@echo "  CC $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR):
	mkdir -p $(OBJDIR)

../disk_files/linux:
	mkdir -p ../disk_files/linux

clean:
	rm -rf $(OBJDIR) $(OUT)
