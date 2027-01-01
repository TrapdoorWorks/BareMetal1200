# Getting started

## Putting it on the stick

Download `baremetal-<version>.zip` and unzip it onto the top of your trapdoor USB stick. It adds one folder, the **app
folder**:

    trapdoor\apps\baremetal1200\
      app.txt            what trapdoor reads: the app's name and program
      bin\Emu68.img      BareMetal1200
      roms\              put your Kickstart here
      README.txt, VERSION.txt, LICENSE.txt, licenses\, SOURCES.txt

All your files go in the app folder too (see Storage). Eject the stick safely before pulling it out: a stick that was
not ejected can be read but not written until a PC has checked it.

## Starting it

Put the stick in, start the machine with the power button, and pick **Bare Metal A1200** from trapdoor's menu. To go
there by itself, choose it as **Default app** in trapdoor's Settings.

## The first time

With no configuration yet, BareMetal1200 opens its own menu. Choose **New...**, open its settings, pick your Kickstart
on the System tab, press OK, then **Start**. **Make default** starts that configuration by itself from then on. See
Configuration.

## Updating

Unzip a newer download onto the stick again. Your ROMs, drives, disks and configurations are not in the download, so
they stay.

## Leaving

A tap of the power button shuts the Amiga down, and holding it for two seconds restarts. Either way you end up back in
trapdoor, which waits for the power button. Both wait for writes to the stick to finish first.

Holding the side button for two seconds goes straight back to trapdoor's menu, after the same wait.
