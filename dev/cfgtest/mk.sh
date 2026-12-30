#!/bin/sh
# a test stick: a default configuration with the system drive and a shared folder
. "$(dirname "$0")/../env.sh"
set -e
here=$LB
img=$HOME/cfgstick.img
rm -f $img
truncate -s 400M $img
mkfs.vfat -F 32 $img >/dev/null
export MTOOLS_SKIP_CHECK=1
for d in baremetal baremetal/configs baremetal/roms baremetal/harddrives baremetal/shared baremetal/shared/Docs baremetal/floppies; do mmd -i $img ::$d; done
mcopy -i $img $KICK ::baremetal/roms/kick31.rom
mcopy -i $img $here/drive.vhd ::baremetal/hardharddrives/system.vhd
mcopy -i $img $here/testdisk.adf ::baremetal/floppies/test.adf
printf 'kickstart=roms/kick31.rom\nharddrive=harddrives/system.vhd\nshared=shared\n' > /tmp/c.cfg
mcopy -i $img /tmp/c.cfg "::baremetal/configs/Workbench.cfg"
printf 'config=Workbench\n' > /tmp/d.txt
mcopy -i $img /tmp/d.txt ::baremetal/configs/default.txt
printf 'hello from the stick\n' > /tmp/h.txt
mcopy -i $img /tmp/h.txt ::baremetal/shared/Hello.txt
mcopy -i $img /tmp/h.txt "::baremetal/shared/Docs/A long file name.txt"
