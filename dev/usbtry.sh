. "$(dirname "$0")/env.sh"
set -e
rm -rf ~/ut; mkdir -p ~/ut
cp -r $BM/h6 $BM/usbtest ~/ut/
find ~/ut -type f -exec sed -i 's/\r$//' {} +
sh ~/ut/usbtest/run.sh ~/ut/out
