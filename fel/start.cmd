@echo off
rem Start Emu68 on THE A1200 over FEL: its messages on the TV, then a 68000 program:
rem start.cmd runs bars.hunk, a test picture; start.cmd speed runs speed.hunk, the speed test. Nothing is written to the NAND; unplug the power to
rem start.cmd rom c:\path\to\kick.rom boots a ROM image of your own, 256 or 512 KB, not encrypted.
rem A disk image after it (880 KB ADF) goes into DF0, write protected.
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
if "%PROGRAM%"=="rom" if not "%~3"=="" goto disk
:go
if "%PROGRAM%"=="speed" set SETTINGS=uEnv-emu68-1800.txt
"%~dp0sunxi-fel.exe" -v -p uboot "%~dp0u-boot-fel.bin" write 0x44000000 "%~dp0Emu68.img" write 0x48000000 "%IMAGE%" write 0x4fa00000 "%~dp0thea1200.dtb" write 0x43100000 "%~dp0%SETTINGS%"
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
exit /b

rem the disk goes behind the ROM in one file; a 256 KB ROM is there twice, to make 512 KB
:disk
if not exist "%~3" echo There is no file "%~3" & exit /b 1
if not "%~z3"=="901120" echo "%~3" is not an 880 KB disk image & exit /b 1
set JOINED=%TEMP%\emu68-rom-adf.bin
if "%~z2"=="262144" (copy /b "%~2"+"%~2"+"%~3" "%JOINED%" >nul) else (copy /b "%~2"+"%~3" "%JOINED%" >nul)
if errorlevel 1 echo Could not put the ROM and the disk together & exit /b 1
set IMAGE=%JOINED%
set SETTINGS=uEnv-emu68-rom-adf.txt
goto go
