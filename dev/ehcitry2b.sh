. "$(dirname "$0")/env.sh"
cd ~/ut/out
pkill -9 -f "[u]sbtest.elf"; sleep 1
rm -f trace.txt
{
    sleep 5; echo "device_del m"; sleep 2
    for e in usb_ehci_qh_ptrs usb_ehci_qtd_ptrs usb_ehci_packet_action usb_ehci_queue_action usb_ehci_portsc_change usb_ehci_port_reset usb_ehci_guest_bug; do echo "trace-event $e on"; done
    echo "device_add usb-mouse,bus=e.0,port=2,id=m"; sleep 4; echo quit
} | stdbuf -oL -eL timeout -s KILL 25 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -D trace.txt -kernel usbtest.elf -serial file:e.txt -monitor stdio -drive if=none,id=d,file=stick.img,format=raw \
    -device qemu-xhci,id=x -device usb-ehci,id=e \
    -device usb-storage,bus=e.0,port=1,drive=d,id=s -device usb-mouse,bus=e.0,port=2,id=m > m.txt 2>&1 &
sleep 16; p=$(pgrep -f "^qemu.*usbtest.elf"); for t in /proc/$p/task/*; do awk "{print \$1, \$2, \$3, \"user\", \$14, \"sys\", \$15}" $t/stat; done; wait; grep -c . m.txt; tail -c 600 m.txt
wc -l trace.txt
sed 's/0x55[0-9a-f]*/Q/' trace.txt > t2.txt
grep -m40 -E "portsc|port_reset|guest_bug|packet|queue_action|qtd" t2.txt
echo ---; awk '/usb_ehci_port_reset/{f=1} f' t2.txt | grep -v "0x44005000" | head -60
echo --- ; tail -15 t2.txt
