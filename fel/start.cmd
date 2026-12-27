@echo off
rem Start BareMetal1200 on THE A1200 over FEL. Nothing is written to the NAND; unplug the power to get the machine back.
rem Connect HDMI first and put the machine in FEL mode.
rem start.cmd starts from your USB stick: the Kickstart its default configuration names, or baremetal\roms\kick31.rom.
rem start.cmd rom c:\path\to\kick.rom boots a ROM image from the PC, 256 or 512 KB, not encrypted.
rem A disk image after it (880 KB ADF) goes into DF0, write protected.
rem Drive lights: both on = the boot loader set up the picture; one off = Emu68 started; both off = it found the picture.
rem The uEnv files are the boot loader's settings. They must keep Unix line ends, so they are files, not written from here.
set PROGRAM=%~1
if "%PROGRAM%"=="" set SETTINGS=uEnv-stick.txt
if "%PROGRAM%"=="" set PAYLOAD=
if "%PROGRAM%"=="" goto run
rem anything but rom is a test program beside this file, such as speed (not in the released kit)
set SETTINGS=uEnv-emu68.txt
set IMAGE=%~dp0%PROGRAM%.hunk
if "%PROGRAM%"=="rom" set IMAGE=%~2
if "%PROGRAM%"=="rom" set SETTINGS=uEnv-emu68-rom.txt
if not exist "%IMAGE%" echo There is no file "%IMAGE%" & exit /b 1
if "%PROGRAM%"=="rom" if not "%~3"=="" goto disk
:go
if "%PROGRAM%"=="speed" set SETTINGS=uEnv-emu68-1800.txt
set PAYLOAD=write 0x48000000 "%IMAGE%"
:run
"%~dp0sunxi-fel.exe" -v -p uboot "%~dp0u-boot-fel.bin" write 0x44000000 "%~dp0Emu68.img" %PAYLOAD% write 0x4fa00000 "%~dp0thea1200.dtb" write 0x43100000 "%~dp0%SETTINGS%"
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
