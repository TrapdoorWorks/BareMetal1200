BareMetal1200 @@VERSION@@: an Amiga on THE A1200 with no operating system underneath.

It is an app for trapdoor, which puts a boot menu on the machine: https://github.com/TrapdoorWorks/trapdoor
Install trapdoor first (its START-HERE.txt says how). BareMetal1200 needs trapdoor 1.0.0 or later.

  1. Unzip this download onto the top of your trapdoor USB stick. It adds trapdoor\apps\baremetal1200\.
  2. Put your own Kickstart ROM (3.1, A1200, 256 or 512 KB, not encrypted) in that folder's roms folder.
     None is included.
  3. Start the machine and pick "Bare Metal A1200" from trapdoor's menu.
  4. The first time, its own menu opens: New..., choose the Kickstart, then Start. "Make default" starts that
     configuration by itself from then on.

To update, unzip a newer download onto the stick again: your ROMs, drives, disks and configurations are not in it.

The user guide is the PDF beside this download on the releases page.
