( Atari 800 / XL / XE emulator loader for f64OS - atari.f                  )
( The emulator core is x86-64 assembly: /atari/atari.bin                  )
( Usage:                                                                  )
(   INCLUDE /atari/atari.f                                                )
(   ATARI <path>        run a cartridge, XEX, ATR or CAS file on a 130XE  )
(   ATARI-800 <path>    the same, on an 800 with OS-B                     )
(   ATARI-BASIC <path>  the same, with BASIC on                           )
(   ATARI-B800 <path>   800 with OS-B and BASIC on                        )
(   ATARI-NONE          start with no program: BASIC READY or self test   )
(   ATARI-QUIET         turn the sound off for the next start             )
(   CAT /atari/cat/xex/s.txt  game names and the commands to start them   )
(                                                                         )
( ROMs: the Atari ROMs in /atari/roms are used first. If they are not     )
(   there, the free AltirraOS and Altirra BASIC ROMs in /atari/altirra    )
(   are used.                                                             )
( Free games [Scorch, KRET - The Mole]: CAT /atari/free/games.txt         )
(   ATARI-UNLOAD        unload this loader and free the dictionary space  )
(                                                                         )
( Keys: F2 OPTION, F3 SELECT, F4 START, F5 RESET, SHIFT+F5 cold start,    )
(   F6 HELP, F7 BREAK, F8 arrow keys joystick/cursor, F9 XL/800,          )
(   F10 BASIC on/off, F12 quit. Joystick: arrows or keypad, fire on ALT,  )
(   right CTRL or keypad 0.                                               )
(                                                                         )
( Memory map while the emulator runs [requires QEMU -m 128M]:             )
(   0F00000 - 0F03FFF  Sound Blaster DMA ring                             )
(   1000000 - 13FFFFF  atari.bin code and data                            )
(   1400000 - 17FFFFF  emulator work memory                               )
(   1C00000 - 1FFFFFF  native stack                                       )
(   2000000 - 3FFFFFF  program file                                       )
(   4000000 - 400BFFF  OS and BASIC ROMs                                  )

DECIMAL

HERE @ LATEST @
CONSTANT ATR-ORIG-LATEST
CONSTANT ATR-ORIG-HERE

HEX
1000000 CONSTANT ATR-BASE
2000000 CONSTANT ATR-STACK
2000000 CONSTANT ATR-FILE
2000000 CONSTANT ATR-FILE-CAP
4000000 CONSTANT ATR-OSXL
4004000 CONSTANT ATR-OSB
4008000 CONSTANT ATR-BASIC
0F00000 CONSTANT ATR-DMA
DECIMAL

( Boot block for atari.bin: 15 cells. See atari/atari.nasm BOOT_* )
15 CELLS ALLOT CONSTANT ATR-BOOT
: ATRB! ( value index -- ) CELLS ATR-BOOT + ! ;

0 VALUE ATR-LD-LBA
0 VALUE ATR-LD-ADDR
0 VALUE ATR-FLAGS
0 VALUE ATR-FSIZE
0 VALUE ATR-XL-SIZE
0 VALUE ATR-OSB-SIZE
0 VALUE ATR-BAS-SIZE
128 ALLOT CONSTANT ATR-NAME
0 VALUE ATR-NLEN

: ATR-LOAD-DE ( de addr -- size )
    TO ATR-LD-ADDR
    DUP DE-LBA TO ATR-LD-LBA
    DE-SIZE DUP 511 + 512 /
    DUP 0> IF
        0 DO
            ATR-LD-LBA I +  ATR-LD-ADDR I 512 * +  SECTOR@
            I 2047 AND 0= IF 46 EMIT THEN
        LOOP
    ELSE
        DROP
    THEN
;

: ATR-FIND-PATH ( addr len -- de | 0 )
    ENTER-PATH-DIR NOT IF 2DROP 0 EXIT THEN
    DUP 0= IF 2DROP ORIG-CWD TO CWD-LBA 0 EXIT THEN
    FIND-ENTRY
    ORIG-CWD TO CWD-LBA
;

( Load a ROM file if it exists. Gives its size, or 0. )
: ATR-ROM ( addr len dest -- size )
    >R ATR-FIND-PATH ?DUP 0= IF R> DROP 0 EXIT THEN
    DUP DE-DIR? IF DROP R> DROP 0 EXIT THEN
    R> ATR-LOAD-DE
;

: ATARI-START ( -- )
    S" /atari/atari.bin" ATR-FIND-PATH ?DUP 0= IF
        ." /atari/atari.bin not found. Build with: make -C atari" CR EXIT
    THEN
    ." Loading atari.bin " ATR-BASE ATR-LOAD-DE DROP CR

    S" /atari/roms/atarixl.rom"  ATR-OSXL  ATR-ROM TO ATR-XL-SIZE
    S" /atari/roms/atariosb.rom" ATR-OSB   ATR-ROM TO ATR-OSB-SIZE
    S" /atari/roms/ataribas.rom" ATR-BASIC ATR-ROM TO ATR-BAS-SIZE
    ( No Atari ROM: use the free AltirraOS and Altirra BASIC ROMs )
    ATR-XL-SIZE 0= IF
        S" /atari/altirra/altirraxl.rom" ATR-OSXL ATR-ROM TO ATR-XL-SIZE
        ATR-XL-SIZE IF ." Using AltirraOS XL" CR THEN
    THEN
    ATR-OSB-SIZE 0= IF
        S" /atari/altirra/altirra800.rom" ATR-OSB ATR-ROM TO ATR-OSB-SIZE
    THEN
    ATR-BAS-SIZE 0= IF
        S" /atari/altirra/altirrabas.rom" ATR-BASIC ATR-ROM TO ATR-BAS-SIZE
        ATR-BAS-SIZE IF ." Using Altirra BASIC" CR THEN
    THEN
    ATR-XL-SIZE ATR-OSB-SIZE OR 0= IF
        ." No OS ROM. Put atarixl.rom or atariosb.rom in /atari/roms." CR EXIT
    THEN

    0 TO ATR-FSIZE
    ATR-NLEN 0> IF
        ATR-NAME ATR-NLEN ATR-FIND-PATH ?DUP 0= IF
            ." File not found: " ATR-NAME ATR-NLEN TELL CR EXIT
        THEN
        DUP DE-DIR? IF DROP ." Is a directory" CR EXIT THEN
        DUP DE-SIZE ATR-FILE-CAP > IF DROP ." File is too large" CR EXIT THEN
        ." Loading " ATR-NAME ATR-NLEN TELL SPACE
        ATR-FILE ATR-LOAD-DE TO ATR-FSIZE CR
    THEN

    1              0 ATRB!
    KSERVICES      1 ATRB!
    ATR-OSXL       2 ATRB!
    ATR-XL-SIZE    3 ATRB!
    ATR-OSB        4 ATRB!
    ATR-OSB-SIZE   5 ATRB!
    ATR-BASIC      6 ATRB!
    ATR-BAS-SIZE   7 ATRB!
    ATR-FILE       8 ATRB!
    ATR-FSIZE      9 ATRB!
    ATR-NAME      10 ATRB!
    ATR-NLEN      11 ATRB!
    ATR-DMA       12 ATRB!
    ATR-FLAGS     13 ATRB!
    ATR-FILE-CAP  14 ATRB!

    ATR-BOOT ATR-BASE ATR-STACK CALL-NATIVE
    CLS
    ?DUP IF
        ." ATARI error: " DUP STRLEN TELL CR
    ELSE
        ." Exited the Atari emulator." CR
    THEN
;

( Read the path that follows, set the flags, start. )
: ATR-RUN ( flags "path" -- )
    TO ATR-FLAGS
    WORD DUP 127 > IF DROP 127 THEN
    DUP TO ATR-NLEN
    ATR-NAME SWAP CMOVE
    ATARI-START
;

: ATARI       ( "path" -- ) 0 ATR-RUN ;
: ATARI-800   ( "path" -- ) 1 ATR-RUN ;
: ATARI-BASIC ( "path" -- ) 2 ATR-RUN ;
: ATARI-B800  ( "path" -- ) 3 ATR-RUN ;
: ATARI-NONE  ( -- ) 2 TO ATR-FLAGS 0 TO ATR-NLEN ATARI-START ;
: ATARI-QUIET ( -- ) ATR-FLAGS 4 OR TO ATR-FLAGS ;

: ATARI-UNLOAD ( -- )
    ATR-ORIG-LATEST LATEST !
    ATR-ORIG-HERE   HERE !
    ." Atari loader unloaded (" UNUSED . ." cells free)" CR
;

." f64OS Atari 800/XL/XE emulator ready." CR
." Type ATARI <path>, or ATARI-NONE for BASIC. F12 quits the emulator." CR
." Free games: CAT /atari/free/games.txt" CR
