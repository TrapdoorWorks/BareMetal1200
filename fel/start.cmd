@echo off
rem Start Emu68 on THE A1200 over FEL. Nothing is written to the NAND; unplug the power to get the machine back.
rem The machine must be in FEL mode. Its output comes out of the serial port, 115200 8N1.
cd /d "%~dp0"
rem the U-Boot environment: light the floppy LED, then start the image with the device tree and no ramdisk
(
  echo #=uEnv
  echo stderr=serial
  echo stdin=serial
  echo stdout=serial
  echo bootcmd=mw.l 0x07022000 0x11717777; mw.l 0x07022010 0x80; booti 0x44000000 - 0x4fa00000
) > uEnv.txt
sunxi-fel.exe -v -p uboot u-boot-fel.bin write 0x44000000 Emu68.img write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
