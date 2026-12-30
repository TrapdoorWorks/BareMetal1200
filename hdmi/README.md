# hdmi

For developing, with `fel/`: releases carry nothing from here. On the machine trapdoor sets up the picture.

Adds a fixed 1280x720 HDMI picture to the boot loader, so its text (and, via `fel/start.cmd`,
Emu68's messages) show on a TV instead of only the serial port. This is one of two things
the boot loader needs beyond stock trapdoor-linux: HDMI output (here) and the stick-boot
logic (`../stick/`).

## build.sh

    hdmi/build.sh [output folder]      # default: ../out/hdmi

Writes nothing to any machine. Needs whatever trapdoor-linux's own `boot/build.sh` needs.
Steps:

1. Clones `TrapdoorWorks/trapdoor-linux` and checks out a pinned commit
   (`TRAPDOOR_COMMIT` in the script — override the repo with `TRAPDOOR_REPO`).
2. Copies `thea_h6_video.c` into that tree's `boot/u-boot/new/drivers/video/`, and
   `u-boot-h6-hdmi.patch` in as `boot/u-boot/0099-h6-hdmi.patch` — trapdoor-linux's
   `boot/build.sh` applies patches from that directory itself.
3. Turns on exFAT support in the U-Boot config (`sed` on trapdoor-linux's `boot/build.sh`),
   since USB sticks are often formatted exFAT and the boot loader reads bare metal files
   from one.
4. Runs trapdoor-linux's own `boot/build.sh`.
5. Checks the resulting `u-boot.config` for `CONFIG_VIDEO_THEA_H6=y` and
   `CONFIG_FS_EXFAT=y` — a driver that silently got configured out would otherwise build
   fine and show nothing — and fails the build if either is missing.
6. Copies `boot/out/u-boot-fel.bin` out to `$out/u-boot-fel.bin`.

## Files

| File | What it is |
|---|---|
| `thea_h6_video.c` | The U-Boot video driver. Drives a fixed 1280x720 picture from a framebuffer through Display Engine 3 mixer 0, the TCON TOP, TCON TV0, and the DesignWare HDMI controller with its Synopsys PHY — no hot-plug or EDID read, and DVI signalling (no HDMI sound), which HDMI TVs accept. The register sequences and PHY tables are taken from Linux 6.12 (`drivers/gpu/drm/sun4i/`, `drivers/clk/sunxi-ng/`); the HDMI controller itself is driven through U-Boot's own `dw_hdmi.c`. Lights: the floppy LED comes on once screen setup starts, the hard drive LED as well once every step reported success. |
| `u-boot-h6-hdmi.patch` | A two-line Kconfig/Makefile patch that wires the driver into U-Boot's build: adds a `VIDEO_THEA_H6` Kconfig option (depends on `MACH_SUN50I_H6` and `DM`, selects `VIDEO` and `VIDEO_DW_HDMI`, defaults to `y`) and an `obj-$(CONFIG_VIDEO_THEA_H6)` line in `drivers/video/Makefile`. |
| `build.sh` | See above. |

## Relation to trapdoor-linux

This directory adds HDMI to trapdoor-linux's existing boot chain rather than replacing
any part of it — trapdoor-linux already builds a working U-Boot/FEL boot path; `hdmi/`
only patches in a video driver and an exFAT filesystem option before that upstream
`boot/build.sh` runs. `../stick/build.sh` similarly patches the same upstream tree for
NAND/stick boot, but separately — it does not reuse `hdmi/build.sh`'s output, and it
does not include the HDMI driver (its driver is rewritten as a NAND-release-specific
copy, see that directory's `build.sh`). The root README's "boot loader with HDMI" is
this directory's output; `.github/workflows/build.yml`'s `emu68` job caches it keyed on
`hashFiles('hdmi/**')` since trapdoor-linux's own build is the slowest step and only
needs rerunning when this directory changes.
