# ecmtest

Two harnesses for `h6/ecm_h6.c`, the USB Ethernet (CDC-ECM) adapter driver. Both are PC/QEMU-only; neither runs
on the H6.

## mock.c / mock.sh

`h6/ecm_h6.c` alone on a PC, against a fabricated USB stack (`mock.c` stands in for control transfers, opening the
adapter, allocating buffers, submitting and recovering transfers) and an RTL8153-like descriptor set. Covers:
descriptor parsing, including truncated and randomly corrupted descriptors; attach and its failure paths (no MAC,
no filter, open or interface failure, allocation failure); sending every frame length through several packet sizes,
and the send queue filling and draining; receiving, including queue wraparound, drops when nobody reads, short
reader buffers, and odd-sized or oversized transfers; link-up/link-down and speed notifications off the interrupt
pipe; the ARP probe sent after a link change; and recovering a halted endpoint, including giving up after repeated
failures and resetting the failure count once a transfer goes well.

Needs gcc with the address and undefined-behaviour sanitisers.

    ecmtest/mock.sh [output folder]

## qemu.c / start.S / support.h / qemu.sh

`h6/usb_h6.c` and `h6/ecm_h6.c` together, built as a bare-metal AArch64 ELF and run under QEMU's `virt` machine with
QEMU's own `usb-net` (a CDC-ECM adapter), `usb-kbd` and `usb-storage`, all on one xHCI controller (optionally behind
a hub). Exercises real USB traffic: ARP, ICMP pings across every frame length from 42 to 1514 bytes, a 2000-frame
burst, disk reads running alongside pings, an unread receive queue that overflows and recovers, and a real halted
interrupt endpoint that the driver has to notice and clear from inside its own poll loop.

Needs `aarch64-linux-gnu-gcc` and `qemu-system-aarch64`.

    ecmtest/qemu.sh [output folder]

Set `HUB=1` to put the devices behind a USB hub instead of directly on the controller.
