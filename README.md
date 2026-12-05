# f64OS
A 64-bit, bootable, preemptively multitasking kernel that loads and runs my 64-bit Forth implementation on a VGA console.
<center>
<kbd>
<img src="https://github.com/tliston/f64OS/blob/main/images/f64OS.png" border=3 bordercolor="white">
<br>Computing up to the 90th Fibonacci number.
</kbd>
</center>

## Overview
* Forth is implemented with a minimal set of bootstrapping words in x64 assembly. The remainder of the language is written in Forth itself.
* Runs under QEMU.
* Preemptively multitasking (w/Yield_task to allow for smoother operation...).
* Status bar (implemented as a second task) shows stack depth and clock ticks.
* Provides a minimal filesystem with directories and subdirectories.
  * LS / CD / MKDIR/ RM / RMDIR / CREATE-FILE / PWD / INCLUDE.
* NEW: Supports full paths for filesystem tools.
* Has a minimal screen-based text editor, written in Forth (edit.f), with the ability to drop back to the Forth interpreter to test code.
* The text editor now keeps track of indentation level (TAB) and saves the current file with the HOME key.
* You can edit any of the files and easily rebuild the os.bin filesystem.
* You can edit the editor (edit.f) inside itself and redeploy immediately to see your changes.
* Runs DOOM as a native 64-bit binary, loaded from the filesystem by Forth. See [doom/README.md](doom/README.md).
* NEW: includes an Atari 800/XL/XE emulator in x86-64 assembly (no C), loaded by Forth (`atari.f`). It runs cartridges, XEX, ATR and CAS files. It uses the Atari ROMs if you supply them. If you do not supply them, it uses the free AltirraOS and Altirra BASIC ROMs that are in the repository. Two free games, Scorch and KRET - The Mole, are also in the repository. See [atari/README.md](atari/README.md).
* Includes a Forth-based 64-bit x86-64 assembler (`asm.f`), loadable via `INCLUDE`, capable of assembling inline native words or standalone flat binaries executed via `CALL-NATIVE`. See [ASM_F.md](ASM_F.md) for more information.
* Includes f64 BASIC V2, a Commodore 64 BASIC V2 interpreter written in Forth, with a C64 screen in VGA mode 13h. It runs the Thatcher program (`thatcher_c64.txt`). See [BASIC.md](BASIC.md).
* Includes a Forth-based Z-Machine interpreter (v1-v5, v7-v8) for Interactive Fiction (IF) games (ex. Zork).
* NEW: f64OS now has a minimal TCP/IP stack. See [NET_F.md](NET_F.md) for additional details.
* NEW: remote.f leverages the TCP/IP stack to provide TELNETD / NET-RECV / NET-SEND / HTTP-FETCH. See [REMOTE_F.md](REMOTE_F.md) for more information.
