( Bare-Metal Llama 2 Transformer Loader for f64OS - llm.f                 )
( Usage:                                                                  )
(   INCLUDE /llm/llm.f                                                    )
(   LLM                        [runs /llm/stories15m.q8]                  )
(   LLM-RUN /path/to/model.q8  [runs any llama2.c fp32 or q8_0 model]     )
(   LLM-UNLOAD                 [unload loader & free dictionary cells]    )
(                                                                         )
( Memory map while LLM runs [requires QEMU -m 128M]:                      )
(   1000000 - 1BFFFFF  llm.bin code, data, and BSS                        )
(   1C00000 - 1FFFFFF  native stack, 4 MiB, grows down from 2000000       )
(   2000000 - 20FFFFF  tokenizer.bin [~430 KiB]                           )
(   2100000 - ...      model weights [.q8 or .bin]                        )
(   after model - 6FFFFFF  arena heap for KV cache, activations, vocab    )

DECIMAL

HERE @ LATEST @
CONSTANT LLM-ORIG-LATEST
CONSTANT LLM-ORIG-HERE

HEX
1000000 CONSTANT LLM-BASE
1C00000 CONSTANT LLM-LIMIT
2000000 CONSTANT LLM-STACK
2000000 CONSTANT TOK-BASE
2100000 CONSTANT MODEL-BASE
7000000 CONSTANT LLM-HEAP-END
DECIMAL

( Boot block for llm.bin: 11 cells. See llm/llm.c struct llm_boot )
11 CELLS ALLOT CONSTANT LLM-BOOT
: LBOOT! ( value index -- ) CELLS LLM-BOOT + ! ;

0 VALUE LLM-LD-LBA
0 VALUE LLM-LD-ADDR
0 VALUE LLM-TOK-SIZE
0 VALUE LLM-MOD-SIZE
64 ALLOT CONSTANT LLM-MOD-NAME
0 VALUE LLM-MOD-NLEN

: LLM-LOAD-DE ( de addr -- size )
    TO LLM-LD-ADDR
    DUP DE-LBA TO LLM-LD-LBA
    DE-SIZE DUP 511 + 512 /
    DUP 0> IF
        0 DO
            LLM-LD-LBA I +  LLM-LD-ADDR I 512 * +  SECTOR@
            I 2047 AND 0= IF 46 EMIT THEN
        LOOP
    ELSE
        DROP
    THEN
;

: LLM-FIND-PATH ( addr len -- de | 0 )
    ENTER-PATH-DIR NOT IF 2DROP 0 EXIT THEN
    DUP 0= IF 2DROP ORIG-CWD TO CWD-LBA 0 EXIT THEN
    FIND-ENTRY
    ORIG-CWD TO CWD-LBA
;

: LLM-START ( model-addr model-len -- )
    DUP 63 > IF DROP 63 THEN
    DUP TO LLM-MOD-NLEN
    LLM-MOD-NAME SWAP CMOVE

    S" /llm/llm.bin" LLM-FIND-PATH ?DUP 0= IF
        ." /llm/llm.bin not found. Build with: make -C llm" CR EXIT
    THEN
    ." Loading llm.bin " LLM-BASE LLM-LOAD-DE DROP CR

    S" /llm/tokenizer.bin" LLM-FIND-PATH ?DUP 0= IF
        ." /llm/tokenizer.bin not found." CR EXIT
    THEN
    ." Loading tokenizer.bin " TOK-BASE LLM-LOAD-DE TO LLM-TOK-SIZE CR

    LLM-MOD-NAME LLM-MOD-NLEN LLM-FIND-PATH ?DUP 0= IF
        ." Model file not found: " LLM-MOD-NAME LLM-MOD-NLEN TELL CR EXIT
    THEN
    ." Loading " LLM-MOD-NAME LLM-MOD-NLEN TELL SPACE
    MODEL-BASE LLM-LOAD-DE TO LLM-MOD-SIZE CR

    1                                                     0  LBOOT!
    KSERVICES                                             1  LBOOT!
    MODEL-BASE                                            2  LBOOT!
    LLM-MOD-SIZE                                          3  LBOOT!
    TOK-BASE                                              4  LBOOT!
    LLM-TOK-SIZE                                          5  LBOOT!
    LLM-MOD-NAME                                          6  LBOOT!
    LLM-MOD-NLEN                                          7  LBOOT!
    MODEL-BASE LLM-MOD-SIZE + 1048575 + 1048575 INVERT AND
                                                          8  LBOOT!
    LLM-HEAP-END                                          9  LBOOT!
    LLM-LIMIT                                             10 LBOOT!

    LLM-BOOT LLM-BASE LLM-STACK CALL-NATIVE
    CLS
    ?DUP IF
        ." LLM error: " DUP STRLEN TELL CR
    ELSE
        ." Exited bare-metal LLM. Type LLM to run again or LLM-UNLOAD to free memory." CR
    THEN
;

: LLM-RUN ( "model-path" -- )
    WORD LLM-START
;

: LLM ( -- )
    S" /llm/stories15m.q8" LLM-START
;

: LLM-UNLOAD ( -- )
    LLM-ORIG-LATEST LATEST !
    LLM-ORIG-HERE   HERE !
    ." LLM loader unloaded (" UNUSED . ." cells free)" CR
;

." f64OS Bare-Metal LLM ready. Type LLM (or LLM-RUN <path>)." CR
