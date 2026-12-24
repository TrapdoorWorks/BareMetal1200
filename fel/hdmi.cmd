@echo off
rem Show the boot loader's text on the TV, over FEL. Nothing is written to the NAND; unplug the power to get the
rem machine back. Connect HDMI first and put the machine in FEL mode.
rem Floppy light: the screen setup started. Hard drive light as well: it finished.
cd /d "%~dp0"
(
  echo #=uEnv
  echo stderr=serial,vidconsole
  echo stdin=serial
  echo stdout=serial,vidconsole
  echo bootcmd=echo; echo; echo "    Hello from THE A1200"; echo; echo "    No Linux here: this is the boot loader."
) > uEnv.txt
sunxi-fel.exe -v -p uboot u-boot-fel.bin write 0x43100000 uEnv.txt
if errorlevel 1 echo It did not start. Is the machine in FEL mode?
