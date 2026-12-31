# ftptest

Tests the FTP server (`h6/ftp/ftp.c` and `h6/ftp_h6.c`) on a PC, with the real `write_h6.c`, `share_h6.c` and
`store_h6.c` over a disk image file. `server.c` puts the machine's `ns_*` socket calls on the PC's sockets and makes up
the rest (what is in use, what the Amiga has open, the restart). `test.py` drives it with Python's `ftplib`, `curl`
and bare sockets. Not tried on a machine.

## What it checks

On FAT32 (512 byte and 4 KB clusters) and exFAT (4 KB and 512 byte clusters):

- round trips of many sizes, replacing, a folder that fills and is made longer, a 12 MB file through curl
- folders, renames, names that are refused, ASCII mode, PORT, REST and APPE refused
- a replacement of `bin/Emu68.img` that ends badly in every way tried (ABOR, reset, both connections closed, curl
  killed, stalled, short of ALLO, not an image): the old file stays and the room comes back
- the server killed after a number of sectors written, as a power cut: old image or new
- a full stick, paths that try to leave the stick, the folders that may not be changed, files in use, the logs, one client only, a stranger on the data
  port, the lockout, `SITE REBOOT`
- `fsck.fat` / `fsck.exfat` after each group

## Running it

    ftptest/run.sh [output folder]

Linux or WSL, with gcc, python3, curl, dosfstools and exfatprogs. Ports 2121 and 50000 on the loopback address must be
free. With `aarch64-linux-gnu-gcc` there, the three source files are also compiled big-endian and freestanding.
