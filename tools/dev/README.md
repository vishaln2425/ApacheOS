# Tablet dev tools

Run the Python scripts with `tools/mtkvenv/bin/python` (it has pyserial). They talk to the tablet's USB
serial shell. The port defaults to `/dev/cu.usbmodemHA1AD60G1`; set `APACHEOS_TTY` to use another one.

| Tool | What it does |
|---|---|
| `tsh.py 'cmd' [timeout]` | Runs a shell command on the tablet and prints the output and `[rc=N]` |
| `tpush.py local /tmp/remote` | Copies a file to the tablet, checked by md5 |
| `tpull.py /remote local` | Copies a file from the tablet |
| `fbshot.py shot.png` | Takes a screenshot of the framebuffer as a landscape 1024x600 PNG |
| `touch.c` | Injects taps and drags on the tablet: `touch tap X Y`, `touch drag X0 Y0 X1 Y1 [ms]` (landscape UI coordinates). Build it with `zig cc -target arm-linux-musleabihf -O2 -static -s` |
| `build_ui.sh` | Builds `build/apacheos-ui` (musl) and `build/apacheos-ui-bionic` (NDK) the same way CI does |
| `boot_swap.py IN OUT path=file ...` | Replaces or adds files in a boot image's ramdisk. The kernel and header are kept, and the output matches what mkbootimg produces. `--list` lists the ramdisk |
| `flash_boot.sh boot.img` | Writes the image to `mmcblk0p23`, but only if that partition's PARTNAME is `boot`, then reads it back and checks the md5 |

Usually it goes like this:

```
tools/dev/build_ui.sh
python tools/dev/tpull.py /dev/mmcblk0p23 cur-boot.img     # or start from a CI apacheos-boot.img
python tools/dev/boot_swap.py cur-boot.img new-boot.img \
    usr/bin/apacheos-ui=build/apacheos-ui usr/bin/apacheos-ui-bionic=build/apacheos-ui-bionic init=rootfs/init
tools/dev/flash_boot.sh new-boot.img
```

`tpull.py` on the partition reads the whole 16 MiB. `boot_swap.py` uses only the sizes in the header, so the padding at the end doesn't matter.
