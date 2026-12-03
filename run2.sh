# AUDIO selects the QEMU audio driver: pa, pipewire, alsa, sdl, or none.
# sb16 gives DOOM sound effects, adlib (OPL2) gives DOOM music.
make && qemu-system-x86_64 -m 128M -drive format=raw,file=os.bin \
    -audiodev ${AUDIO:-pa},id=snd0 -display sdl \
    -device sb16,audiodev=snd0 -device adlib,audiodev=snd0 \
    -netdev bridge,id=net0,br=virbr0 \
    -device e1000,netdev=net0,mac=52:54:00:12:34:56
