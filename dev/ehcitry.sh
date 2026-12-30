# usage: ehcitry.sh <case>
. "$(dirname "$0")/env.sh"
cd ~/ut/out
add_m="device_add usb-mouse,bus=e.0,port=2,id=m"
{
    sleep 5
    case $1 in
    del) echo "device_del m"; sleep 3 ;;
    delstick) echo "device_del s"; sleep 3 ;;
    mouse) echo "device_del m"; sleep 2; echo "$add_m"; sleep 3; echo "mouse_move -4 4"; sleep 1 ;;
    stick) echo "device_del s"; sleep 2; echo "device_add usb-storage,bus=e.0,port=1,drive=d,id=s"; sleep 8 ;;
    esac
    echo "info usb"; sleep 1
    echo quit
} | timeout -s KILL 30 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -kernel usbtest.elf -serial file:e.txt -monitor stdio -drive if=none,id=d,file=stick.img,format=raw \
    -device qemu-xhci,id=x -device usb-ehci,id=e \
    -device usb-storage,bus=e.0,port=1,drive=d,id=s -device usb-mouse,bus=e.0,port=2,id=m > m.txt 2>&1
echo "case $1 rc $?"
grep -v "^dbg pipe" e.txt | tail -12
grep -E "Device|Error|error" m.txt | tail -5
