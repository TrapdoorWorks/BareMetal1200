@echo off
rem Start Emu68 on THE A1200 over FEL: its messages on the TV, then bars.hunk, a 68000 test picture. Nothing is written to the NAND; unplug the power to
rem get the machine back. Connect HDMI first and put the machine in FEL mode.
rem Drive lights: both on = the boot loader set up the picture; one off = Emu68 started; both off = it found the picture.
rem uEnv-emu68.txt is the boot loader's settings. It must keep Unix line ends, so it is a file, not written from here.
"%~dp0sunxi-fel.exe" -v -p uboot "%~dp0u-boot-fel.bin" write 0x44000000 "%~dp0Emu68.img" write 0x48000000 "%~dp0bars.hunk" write 0x4fa00000 "%~dp0thea1200.dtb" write 0x43100000 "%~dp0uEnv-emu68.txt"
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
