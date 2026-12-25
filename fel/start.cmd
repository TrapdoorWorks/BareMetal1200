@echo off
rem Start Emu68 on THE A1200 over FEL: its messages on the TV, then a 68000 program:
rem start.cmd runs bars.hunk, a test picture; start.cmd speed runs speed.hunk, the speed test. Nothing is written to the NAND; unplug the power to
rem start.cmd rom c:\path\to\kick.rom boots a ROM image of your own, 256 or 512 KB, not encrypted.
rem get the machine back. Connect HDMI first and put the machine in FEL mode.
rem Drive lights: both on = the boot loader set up the picture; one off = Emu68 started; both off = it found the picture.
rem uEnv-emu68.txt is the boot loader's settings. It must keep Unix line ends, so it is a file, not written from here.
set PROGRAM=%~1
if "%PROGRAM%"=="" set PROGRAM=bars
rem The speed test runs the processor at 1.8 GHz, as Trapdoor Linux does; the boot loader leaves it at 888 MHz. There
rem is no temperature protection here: unplug the machine when you have read the figures.
set SETTINGS=uEnv-emu68.txt
set IMAGE=%~dp0%PROGRAM%.hunk
if "%PROGRAM%"=="rom" set IMAGE=%~2
if "%PROGRAM%"=="rom" set SETTINGS=uEnv-emu68-rom.txt
if not exist "%IMAGE%" echo There is no file "%IMAGE%" & exit /b 1
if "%PROGRAM%"=="speed" set SETTINGS=uEnv-emu68-1800.txt
"%~dp0sunxi-fel.exe" -v -p uboot "%~dp0u-boot-fel.bin" write 0x44000000 "%~dp0Emu68.img" write 0x48000000 "%IMAGE%" write 0x4fa00000 "%~dp0thea1200.dtb" write 0x43100000 "%~dp0%SETTINGS%"
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
