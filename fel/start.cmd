@echo off
rem Start Emu68 on THE A1200 over FEL, with its messages on the TV. Nothing is written to the NAND; unplug the power to
rem get the machine back. Connect HDMI first and put the machine in FEL mode.
rem Lights: both on = the boot loader set up the picture; hard drive off = Emu68 started; both off = it found the picture.
cd /d "%~dp0"
rem the U-Boot environment: keep the device tree where it is loaded (Emu68 takes the top of memory), then start the image
(
  echo #=uEnv
  echo stderr=serial,vidconsole
  echo stdin=serial
  echo stdout=serial,vidconsole
  echo fdt_high=0xffffffffffffffff
  echo bootcmd=fdt addr 0x4fa00000; fdt resize 4096; booti 0x44000000 - 0x4fa00000
) > uEnv.txt
sunxi-fel.exe -v -p uboot u-boot-fel.bin write 0x44000000 Emu68.img write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
