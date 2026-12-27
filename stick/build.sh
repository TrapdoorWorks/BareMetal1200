#!/bin/bash
# The boot loader for the NAND that can start bare metal from a USB stick: Trapdoor Linux's boot chain (v1.1.1), and
# waits for the power button as before, then looks for a stick. With two presses of the button and the stick holding
# baremetal/bin/Emu68.img, it starts that, with the Kickstart that the default configuration names
# (baremetal/configs), or baremetal/roms/kick31.rom. Otherwise it starts Linux from the NAND.
# usage: stick/build.sh [output folder]     Writes nothing to any machine. Needs what trapdoor-linux's boot/build.sh needs.
# Results: uboot-nand.raw (NAND page image of the boot loader, for blocks 480 and 496) and u-boot-fel-test.bin (the same
# boot loader behind the first stage, to try it over FEL before it is written).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(realpath -m "${1:-$here/../out/stick}")
TRAPDOOR_REPO=${TRAPDOOR_REPO:-https://github.com/TrapdoorWorks/trapdoor-linux.git}
TRAPDOOR_COMMIT=2772f92
T=$out/trapdoor-linux
rm -rf "$T"; mkdir -p "$out"
git clone -q "$TRAPDOOR_REPO" "$T"
git -C "$T" checkout -q $TRAPDOOR_COMMIT

python3 -I - "$T/boot/build.sh" "$out/bootcommand.txt" <<'EOF'
import sys
path, keep = sys.argv[1:]
s = open(path).read().replace('\r\n', '\n')
lines = s.split('\n')
at = [i for i, l in enumerate(lines) if l.startswith("BOOTCMD='")]
assert len(at) == 1
old = lines[at[0]][len("BOOTCMD='"):-1]
start, linux = old.split('then setenv bootargs', 1)
# the sockets' 5 V (PM0 out, high), first thing, so that a stick is awake by the time the button is pressed
# (names of its own: an environment variable hides a loop variable of the same name, and "d" once cost the stick search)
power = ('setexpr.l thea_pc *0x07022024; setexpr thea_pc ${thea_pc} "|" 7; setexpr thea_pc ${thea_pc} "^" 6; mw.l 0x07022024 ${thea_pc}; '
         'setexpr.l thea_pd *0x07022034; setexpr thea_pd ${thea_pd} "|" 1; mw.l 0x07022034 ${thea_pd}; ')
# The stick is looked at after the button, so that it can be put in while the machine waits; the wait itself reads the
# sockets (thea_stick.h). Every drive is tried. thea_taps is how often the button was tapped.
# Emu68.img is what says a drive has bare metal on it. The device tree it gets is the boot loader's own. From a configuration only
# the one key asked for is imported ("env import ... kickstart"), so no other key can hide a variable used here.
have = ('for thea_n in 0 1 2 3; do if test -z "${thea_dev}"; then '
        'if load usb ${thea_n} 0x44000000 baremetal/bin/Emu68.img; then setenv thea_dev ${thea_n}; fi; fi; done; ')
kickstart = ('setenv config; setenv kickstart; setenv thea_size; '
             'if load usb ${thea_dev} 0x43200000 baremetal/configs/default.txt; then '
             'env import -t -r 0x43200000 ${filesize} config; fi; '
             'if test -n "${config}"; then if load usb ${thea_dev} 0x43200000 "baremetal/configs/${config}.cfg"; then '
             'env import -t -r 0x43200000 ${filesize} kickstart; fi; fi; '
             'if test -n "${kickstart}"; then if load usb ${thea_dev} 0x48000000 "baremetal/${kickstart}"; then '
             'setenv thea_size ${filesize}; fi; fi; '
             'if test -z "${thea_size}"; then if load usb ${thea_dev} 0x48000000 baremetal/roms/kick31.rom; then '
             'setenv thea_size ${filesize}; fi; fi; ')
# the clock of the AXI bus is moved aside while its source is changed, then Emu68 is started
boot = ('thea_screen; setexpr.l axi *0x03001500; setexpr xtal ${axi} "&" 0xfcffffff; mw.l 0x03001500 ${xtal}; '
        'setexpr.l pll *0x03001000; setexpr pll ${pll} "&" 0xffff00ff; setexpr pll ${pll} "|" 0x4a00; '
        'mw.l 0x03001000 ${pll}; sleep 0.1; mw.l 0x03001500 ${axi}; md.l 0x03001000 1; '
        'setenv fdt_high 0xffffffffffffffff; setenv initrd_high 0xffffffffffffffff; '
        'fdt move ${fdtcontroladdr} 0x4fa00000 0x20000; fdt addr 0x4fa00000; fdt resize 4096; booti 0x44000000 0x48000000:${thea_size} 0x4fa00000; '
        'setenv fdt_high; setenv initrd_high; ')
# What was loaded from the stick has overwritten Linux's, which is then loaded again.
stick = ('if thea_nand wait; then setenv thea_dev; if test "${thea_taps}" = 2; then ' + have +
         'if test -n "${thea_dev}"; then thea_screen on; '
         + kickstart + 'if test -n "${thea_size}"; then ' + boot +
         'else echo No Kickstart on the stick.; fi; thea_nand load 64; fi; usb stop; fi; fi; ')
assert start.count('if thea_nand load 64; ') == 1
start = start.replace('if thea_nand load 64; ', power + 'if thea_nand load 64; ')
new = start + 'then ' + stick + 'setenv bootargs' + linux
assert "'" not in new
# U-Boot's shell takes the same if/for syntax: a command it cannot read stops the machine at its prompt
import subprocess; subprocess.run(['bash', '-n', '-c', new], check=True)
# the build writes this with sed, where an & stands for what was matched unless escaped
lines[at[0]] = "BOOTCMD='" + new.replace('&', '\\&') + "'"
s = '\n'.join(lines)
a = '--disable ENV_IS_IN_FAT'
assert s.count(a) == 1
s = s.replace(a, a + ' --enable FS_EXFAT --enable VIDEO_THEA_H6 --disable VIDEO_LOGO --enable CMD_CACHE')
open(path, 'w', newline='\n').write(s)
open(keep, 'w', newline='\n').write(new)
EOF
# the wait for the power button also watches the sockets
cp "$here/thea_stick.h" "$here/thea_splash.h" "$T/boot/u-boot/new/cmd/"
python3 -I "$here/splash.py" "$here/splash.raw.xz" "$T/boot/u-boot/new/cmd/thea_splash_data.h"
python3 -I - "$T/boot/u-boot/new/cmd/thea_leds.h" <<'EOF'
import sys
path = sys.argv[1]
s = open(path).read().replace('\r\n', '\n')
def sub(a, b):
    global s
    assert s.count(a) == 1, a
    s = s.replace(a, b)
sub('static int led_wait(void)\n{\n\tled_loading = 0;\n',
    '#include "thea_stick.h"\n\nstatic int led_wait(void)\n{\n\tled_loading = 0;\n\tstick_first();\n')
# the button is asked for once: if the stick's script comes back, Linux is loaded again and started without a press
sub('\tif (!led_pressed && !led_reboot) {\n', '\tif (!led_pressed && !led_reboot && !stick_waited) {\n')
sub('\tled_set(PL_POWER, 1);\n\tprintf("THEA: %s', '\tif (!stick_waited)\n\t\tstick_count();\n\tstick_waited = 1;\n\tled_set(PL_POWER, 1);\n\tprintf("THEA: %s')
# taps are counted wherever the button is looked at (thea_stick.h)
sub('/* two low reads in a row count as a press */\n', 'static void stick_tap(void);\n\n/* two low reads in a row count as a press */\n')
sub('\tif (led_low_reads >= 2 && !led_pressed) {\n', '\tstick_tap();\n\tif (led_low_reads >= 2 && !led_pressed) {\n')
sub('\t\t\tled_button();\n\t\t\tmdelay(10);\n', '\t\t\tled_button();\n\t\t\tstick_watch();\n\t\t\tmdelay(10);\n')
open(path, 'w', newline='\n').write(s)
EOF
# the screen stays dark on the way to Linux: HDMI is only switched on once thea_screen is set. Its driver leaves the
# lights to the boot loader's own code
python3 -I - "$T/boot/u-boot/new/drivers/video/thea_h6_video.c" <<'EOF'
import os, sys
path = sys.argv[1]
s = open(path).read().replace('\r\n', '\n')
def sub(a, b):
    global s
    assert s.count(a) == 1, a
    s = s.replace(a, b)
sub('#include <dw_hdmi.h>\n', '#include <dw_hdmi.h>\n#include <env.h>\n')
# THEA_ALWAYS_SCREEN=1: a build to look into things with, its screen on from the start so that its messages show
if not os.environ.get('THEA_ALWAYS_SCREEN'):
    sub('\twritel(0x11717777, PL_CFG);\n\tsetbits_le32(PL_DATA, BIT(7));\t\t/* floppy light: started */\n',
        '\tif (!env_get("thea_screen"))\n\t\treturn -ENODEV;\n')
sub('\tsetbits_le32(PL_DATA, BIT(6));\t\t/* hard drive light: done */\n', '')
open(path, 'w', newline='\n').write(s)
EOF
bash "$T/boot/build.sh" "$out/work"

B=$out/work/boot/out
python3 -I - "$B/u-boot.config" "$out/bootcommand.txt" <<'EOF'
import sys
config = open(sys.argv[1]).read().split('\n')
for want in ('CONFIG_FS_EXFAT=y', 'CONFIG_VIDEO_THEA_H6=y', 'CONFIG_CMD_CACHE=y', 'CONFIG_CMD_GO=y'):
    assert want in config, want + ' is not in this build'
got = [l for l in config if l.startswith('CONFIG_BOOTCOMMAND=')][0].split('=', 1)[1][1:-1].replace('\\"', '"')
assert got == open(sys.argv[2]).read(), 'the boot command in the build is not the one asked for:\n' + got
EOF
cp "$B/uboot-nand.raw" "$out/"
cp "$B/sunxi-spl.bin" "$out/u-boot-fel-test.bin"
truncate -s 32768 "$out/u-boot-fel-test.bin"
cat "$B/u-boot.itb" >> "$out/u-boot-fel-test.bin"
ls -l "$out/uboot-nand.raw" "$out/u-boot-fel-test.bin" "$B/u-boot.itb"
