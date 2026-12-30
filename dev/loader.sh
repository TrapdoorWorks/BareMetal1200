# build trapdoor-linux's boot chain from the working tree, with sources already on this PC. Writes to no machine.
. "$(dirname "$0")/env.sh"
set -e
rm -rf ~/loaderbuild && mkdir -p ~/loaderbuild/src
cp -r $BM/../trapdoor-linux/boot ~/loaderbuild/src/
find ~/loaderbuild/src -type f ! -name '*.xz' -exec sed -i 's/\r$//' {} +
TFA_REPO=$HOME/trapdoor-test/boot/tf-a UBOOT_REPO=$HOME/trapdoor-test/boot/u-boot \
  bash ~/loaderbuild/src/boot/build.sh ~/loaderbuild/work > ~/loaderbuild/build.log 2>&1 || { echo FAILED; tail -30 ~/loaderbuild/build.log; exit 1; }
grep -niE "thea_leds|thea_nand\.c.*warn|warning: .*thea" ~/loaderbuild/build.log | head
cd ~/loaderbuild/work/boot/out && ls -l && sha256sum boot0-nand.raw uboot-nand.raw
rm -rf $LB/loader && cp -r . $LB/loader
