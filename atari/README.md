# Atari 800 / XL / XE emulator for f64OS

This folder holds an Atari 8-bit computer emulator that runs on bare metal
in f64OS. The emulator core is x86-64 assembly (NASM). A Forth loader,
`disk_files/atari/atari.f`, loads the core and the files, and starts the
core with `CALL-NATIVE`. The emulator does not use C, and it does not run
in the Linux emulator.

## What the emulator does

The emulator has these parts:

- A 6502 CPU with all 256 opcodes, the undocumented opcodes, and the NMOS
  decimal mode.
- ANTIC with the display list, the character and map modes 2 to F, and
  the horizontal and vertical scroll.
- ANTIC DMA cycle steal, WSYNC, the display list interrupt (DLI), the
  VBI, and the player and missile DMA.
- GTIA with players, missiles, the priority logic, collisions, the GTIA
  modes 9, 10 and 11, and color changes in the middle of a line.
- POKEY with the four audio outputs, the polynomial counters, the high-pass
  filters, the timer IRQs, the keyboard, and the serial port.
- A PIA with the joystick port and the XL/XE memory control (130XE, 128 KB).
- A disk drive (D1) for ATR and XFD files, through a patched SIO procedure in
  the OS and through the POKEY serial port.
- Cassette (CAS) files, XEX files, and cartridge files (CART or raw).

The display is VGA mode 13h (320 x 200, 256 colors). The sound goes to a
Sound Blaster 16 at port 220h, IRQ 5, DMA line 1. The emulator runs at
the NTSC rate of 59.92 frames each second.

## The files

| File | Function |
|------|----------|
| `atari.nasm` | Top file: memory map, boot block offsets, include list |
| `platform.inc` | Entry, VGA, PIT, keyboard queue, Sound Blaster, exit |
| `cpu.inc` | 6502 CPU |
| `mem.inc` | Memory map, PIA, XE banks, cartridge banks, SIO patch |
| `antic.inc` | ANTIC and GTIA |
| `pokey.inc` | POKEY sound, timers, keyboard and serial port |
| `sio.inc` | Disk, XEX loader, cassette, serial device |
| `machine.inc` | ROM selection, file type, boot, frame loop, key map |
| `palette.inc` | NTSC palette, made by `tools/gen_palette.py` |
| `tools/import_games.py` | Copies the ROMs and games into `disk_files/atari` |
| `../disk_files/atari/altirra/` | AltirraOS and Altirra BASIC ROMs, and their notice |
| `../disk_files/atari/free/` | Free games, their licenses, and a catalog |

## Build

The emulator uses only NASM. It does not use a C compiler. Do one of these steps:

- On Windows, run `.\run.ps1`. The script makes `atari.bin` before it
  makes the disk image.
- On Linux, run `make`. The top-level Makefile runs `make -C atari`.

The output file is `disk_files/atari/atari.bin`.

## The ROMs

The emulator must have an OS ROM. It can use two sets of ROMs:

| Folder | Files | Source |
|--------|-------|--------|
| `/atari/roms` | `atarixl.rom`, `atariosb.rom`, `ataribas.rom` | Atari ROMs. They are copyrighted, and git does not keep them. |
| `/atari/altirra` | `altirraxl.rom`, `altirra800.rom`, `altirrabas.rom` | AltirraOS and Altirra BASIC by Avery Lee. These ROMs are free, and git keeps them. |

The loader uses each Atari ROM that is in `/atari/roms`. For each Atari ROM
that is not there, the loader uses the Altirra ROM. Thus the emulator
operates after a clone of the repository, with no other files. When the
loader uses an Altirra ROM, it shows "Using AltirraOS XL" or
"Using Altirra BASIC".

The license notice for the Altirra ROMs is in
`disk_files/atari/altirra/NOTICE.txt`. Keep this notice with the ROMs.

Most software operates with AltirraOS. Some software uses addresses in the
Atari OS directly, and this software does not operate with AltirraOS. Use
the Atari ROMs for this software. See the test results.

## The free games

The folder `disk_files/atari/free/` holds two games that you can copy. Git
keeps them, so you can start a game after a clone of the repository:

| File | Game | License |
|------|------|---------|
| `scorch.xex` | Scorch v1.56 by Tomasz Pecko and Pawel Kalinowski | Unlicense (public domain) |
| `scorch.car` | Scorch v1.56, cartridge (CART type 42, Atarimax 1 MB) | Unlicense (public domain) |
| `mole.xex` | KRET - The Mole by GSD | MIT |

The files `SCORCH.txt` and `MOLE.txt` give the source, the commit and the
license of each game. Keep these files with the games.

To start a free game, load the loader and type the command from the catalog:

```
CAT /atari/free/games.txt
ATARI /atari/free/scorch.xex
```

The test started the three files on the 130XE and the XEX files on the 800,
with the Atari ROMs.

## Put the Atari ROMs and the games on the disk

The Atari ROMs and the games are copyrighted. Git does not keep them. Put
them in the `atari800/` folder, then run this command from the repository root:

```
python3 atari/tools/import_games.py
```

The script does these steps:

1. It copies `ATARIXL.ROM`, `ATARIOSB.ROM` and `ATARIBAS.ROM` from
   `atari800/OS/` to `disk_files/atari/roms/`.
2. It copies the cartridges, cassettes, XEX files and ATR files to
   `disk_files/atari/<type>/<letter>/<part>/`.
3. It gives each game a short name, because a file name in f64OS has
   15 characters or fewer.
4. It puts 60 files or fewer in each folder, because a folder in f64OS
   holds 64 entries.
5. It writes a catalog for each type and letter in
   `disk_files/atari/cat/<type>/<letter>.txt`.

To copy only some games, use `--types cart,xex` or `--letters abc`.
The full library is 7,624 games and 340 MB. The disk image is then 386 MB.

Then build the disk image again.

## Start the emulator

QEMU must have 128 MB of memory (`-m 128M`). The `run.ps1` script and
`run2.sh` give it 128 MB. On Windows, do these steps:

1. Run `.\run.ps1 -NoDoom`. The script builds `atari.bin` and the disk
   image, and starts f64OS in a QEMU window.
2. At the Forth prompt, load the loader:

   ```
   INCLUDE /atari/atari.f
   ```

3. Find the game in a catalog. The catalogs have one file for each type
   and each first letter:

   ```
   CAT /atari/cat/xex/s.txt
   ```

4. Type the command from the catalog line:

   ```
   ATARI /atari/xex/s/1/salmonrun.xex
   ```

5. Push F12 to go back to Forth. Then you can start a different game.

You must do step 2 only one time after each start of f64OS.

Each catalog line gives the Forth word, the path, and the full game name.
This is an example:

```
ATARI        /atari/xex/s/1/salmonrun.xex     Salmon Run (1982)(APX).xex
```

The catalog folders are `cart`, `cas`, `xex` and `atr`. The file `0.txt`
gives the titles that start with a digit or a symbol.

| Word | Machine |
|------|---------|
| `ATARI <path>` | 130XE with OS rev 4, BASIC off |
| `ATARI-800 <path>` | 800 with OS-B, BASIC off |
| `ATARI-BASIC <path>` | 130XE with BASIC on |
| `ATARI-B800 <path>` | 800 with OS-B and BASIC on |
| `ATARI-NONE` | 130XE with BASIC on and no file |
| `ATARI-QUIET` | No sound for the next start |
| `ATARI-UNLOAD` | Remove the loader from the dictionary |

The import script selects the word from the tags in the game name. The tag
`[OSb]` selects the 800. The tag `[Basic]` selects BASIC.

The emulator types the cassette keys for you:

- A boot cassette starts with START held at power-on. The emulator then
  pushes SPACE for the OS beep.
- A BASIC cassette starts with `CLOAD` (or `ENTER "C:"`), SPACE for the
  beep, and `RUN` when the load is complete.
- Some loaders open the cassette again for a second file. The OS then
  beeps again. If the cassette does not move for 1.5 seconds before its last
  record, the emulator pushes SPACE.

The emulator reads a cassette through the patched SIO procedure. Thus a
cassette loads in approximately 3 seconds. When the OS opens the cassette, it
usually waits 9.6 seconds for the tape leader. The emulator changes this
wait to 2 frames in the OS ROM in memory. It makes this change in the Atari
XL OS, in OS-B and in AltirraOS.

## Keys

| Key | Atari function |
|-----|----------------|
| F1 | Show the help line for F8 to F10 |
| F2 | OPTION |
| F3 | SELECT |
| F4 | START |
| F5 | RESET |
| Shift+F5 | Cold start |
| F6 | HELP |
| F7 | BREAK |
| F8 | Arrow keys: joystick or cursor keys |
| F9 | Change between the 130XE and the 800 |
| F10 | BASIC on or off (cold start) |
| F12 | Stop the emulator and go back to Forth |
| Pause | Stop or continue the emulation |
| Arrow keys, keypad | Joystick 1 |
| Alt, right Ctrl, keypad 0, keypad 5 | Joystick fire button |
| Home | CLEAR |
| End | Atari (inverse video) key |
| Page Up | HELP |

The emulator puts the key presses in a queue. It gives one key press to the
Atari each 3 frames, so that the OS reads each key before the next key.

## Memory map

| Address | Contents |
|---------|----------|
| 0F00000 to 0F03FFF | Sound Blaster DMA ring |
| 1000000 to 13FFFFF | `atari.bin` code and data |
| 1400000 to 17FFFFF | Emulator work memory |
| 1C00000 to 1FFFFFF | Native stack |
| 2000000 to 3FFFFFF | Game file (32 MB maximum) |
| 4000000 to 400BFFF | OS and BASIC ROMs |

## Test results

The test used QEMU with no display, the monitor `sendkey` command, and the
monitor `screendump` command.

### With the Atari ROMs

The test started 55 files and BASIC with no file. These are the results:

- BASIC: a program in BASIC started and ran.
- Cartridges: 8 of 9 started. These include Star Raiders II, Mario Bros,
  Crystal Castles, Crime Buster, David's Midnight Magic and SpartaDOS X.
- XEX files: 11 of 11 started.
- ATR files: 22 of 25 started. A data disk gave BOOT ERROR, a BASIC disk
  with no DOS gave "No DOS", and a data disk showed a request for the program disk.
  An Atari computer gives the same results.
- 800 (OS-B) titles and BASIC titles started.
- Cassettes: 9 of 10 started. These include Shamus, Captain Cosmo, Jet Boot
  Jack, Aztec, Air-Raid! and a BASIC cassette (CLOAD and RUN).
- Inputs: START, the joystick and the fire button worked in Mario Bros.
- RESET worked on the 130XE and on the 800.
- Sound: the QEMU WAV recorder got the POKEY music of Sidewinder II.

### With the Altirra ROMs only

The test started 19 files and BASIC with no file. The result of 17 of
the 20 tests was correct:

- Altirra BASIC: a program in BASIC started and ran.
- XEX files, ATR files and cartridges on the 130XE: 8 of 8 started.
- Cassettes on the 130XE: 3 of 5 started (Jet Boot Jack, Aztec, Captain
  Cosmo). Preppie! and Basic Turbo 2000 stopped after their first records.
  Their loaders operate with the Atari ROMs.
- Titles on the 800: 5 of 6 started. These include two cassettes.
  Demon Attack (ATR) showed a black screen. It operates with OS-B.
- A BASIC title (ATR) started.

### Speed

In QEMU with no KVM, the emulator uses 2.4 ms for each frame. On an
Atari computer, one frame is 16.7 ms.

## Known problems

- Some software does not operate with AltirraOS. Use the Atari ROMs for it.

- The cartridge "Test Atari 65-130XE R.2" shows "SYSTEM ERROR CODE-01".
- The cassette "Stealth (1984)(Broderbund)" stops after its loader. On the
  800, it gives BOOT ERROR.
- The emulator does not do the PAL frame rate.
- The emulator does not do the light pen, the paddles, or a second joystick.
- Only drive D1 is available. The emulator keeps disk writes in memory, and
  it does not save them when it stops.

## Debug switches

Assemble with these switches to send data to COM1:

- `-DKEYDEBUG`: each key press and release.
- `-DPERFDEBUG`: the time for each 300 frames.
- `-DSIODEBUG`: the device, command, address and result of each patched SIO operation.
