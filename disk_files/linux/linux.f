( Bare-Metal RISC-V Linux Loader for f64OS - linux.f                      )
( Powered by cnlohr's mini-rv32ima                                        )
( Usage:                                                                  )
(   INCLUDE /linux/linux.f                                                )
(   LINUX                       [boots /linux/linux.img with 64 MiB RAM]  )
(       while in Linux, "poweroff" will shut down the image and return    )
(       you back to the Forth REPL.                                       )
(   LINUX-RUN /path/to/Image    [boots a custom RISC-V Linux Image]       )
(   LINUX-UNLOAD                [unload loader & free dictionary cells]   )
(                                                                         )
( Memory map while Linux runs [requires QEMU -m 128M]:                    )
(   1000000 - 1BFFFFF  linux.bin code, data, and BSS                      )
(   1C00000 - 1FFFFFF  native stack, 4 MiB, grows down from 2000000       )
(   2000000 - 5FFFFFF  64 MiB RISC-V guest RAM [guest 0x80000000..]       )

DECIMAL

HERE @ LATEST @
CONSTANT LNX-ORIG-LATEST
CONSTANT LNX-ORIG-HERE

HEX
1000000 CONSTANT LNX-BASE
1C00000 CONSTANT LNX-LIMIT
2000000 CONSTANT LNX-STACK
2000000 CONSTANT LNX-RAM-BASE
4000000 CONSTANT LNX-RAM-SIZE
DECIMAL

( Boot block for linux.bin: 6 cells. See linux/linux.c struct linux_boot )
6 CELLS ALLOT CONSTANT LNX-BOOT
: LNXB! ( value index -- ) CELLS LNX-BOOT + ! ;

0 VALUE LNX-LD-LBA
0 VALUE LNX-LD-ADDR
0 VALUE LNX-IMG-SIZE
64 ALLOT CONSTANT LNX-IMG-NAME
0 VALUE LNX-IMG-NLEN

: LNX-LOAD-DE ( de addr -- size )
    TO LNX-LD-ADDR
    DUP DE-LBA TO LNX-LD-LBA
    DE-SIZE DUP 511 + 512 /
    DUP 0> IF
        0 DO
            LNX-LD-LBA I +  LNX-LD-ADDR I 512 * +  SECTOR@
            I 2047 AND 0= IF 46 EMIT THEN
        LOOP
    ELSE
        DROP
    THEN
;

: LNX-FIND-PATH ( addr len -- de | 0 )
    ENTER-PATH-DIR NOT IF 2DROP 0 EXIT THEN
    DUP 0= IF 2DROP ORIG-CWD TO CWD-LBA 0 EXIT THEN
    FIND-ENTRY
    ORIG-CWD TO CWD-LBA
;

: LINUX-START ( img-addr img-len -- )
    DUP 63 > IF DROP 63 THEN
    DUP TO LNX-IMG-NLEN
    LNX-IMG-NAME SWAP CMOVE

    S" /linux/linux.bin" LNX-FIND-PATH ?DUP 0= IF
        ." /linux/linux.bin not found. Build with: make -C linux" CR EXIT
    THEN
    ." Loading linux.bin " LNX-BASE LNX-LOAD-DE DROP CR

    LNX-IMG-NAME LNX-IMG-NLEN LNX-FIND-PATH ?DUP 0= IF
        ." Kernel image not found: " LNX-IMG-NAME LNX-IMG-NLEN TELL CR EXIT
    THEN
    ." Loading " LNX-IMG-NAME LNX-IMG-NLEN TELL SPACE
    LNX-RAM-BASE LNX-LOAD-DE TO LNX-IMG-SIZE CR

    1              0 LNXB!
    KSERVICES      1 LNXB!
    LNX-RAM-BASE   2 LNXB!
    LNX-RAM-SIZE   3 LNXB!
    LNX-IMG-SIZE   4 LNXB!
    LNX-LIMIT      5 LNXB!

    LNX-BOOT LNX-BASE LNX-STACK CALL-NATIVE
    CLS
    ?DUP IF
        ." LINUX error: " DUP STRLEN TELL CR
    ELSE
        ." Exited Linux. Type LINUX to boot again or LINUX-UNLOAD to free memory." CR
    THEN
;

: LINUX-RUN ( "img-path" -- )
    WORD LINUX-START
;

: LINUX ( -- )
    S" /linux/linux.img" LINUX-START
;

: LINUX-UNLOAD ( -- )
    LNX-ORIG-LATEST LATEST !
    LNX-ORIG-HERE   HERE !
    ." Linux loader unloaded (" UNUSED . ." cells free)" CR
;

." f64OS RISC-V Linux loader ready. Type LINUX (or LINUX-RUN <path>)." CR
." Login as root (no password) and while in Linux, use the 'poweroff'" CR
." command to exit and return to Forth." CR
