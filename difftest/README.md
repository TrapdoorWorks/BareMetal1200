# difftest: the drive checkpoint layer on a PC

`h6/diffvhd_h6.c` keeps a checkpoint of a hard drive: a differencing VHD in a side file of fixed length, over a fixed
VHD that is not touched until the checkpoint is merged. The machine uses it through `h6/checkpoint_h6.c`, which
has its own test (`cptest/`).

## run.sh (Linux or WSL)

    difftest/run.sh            # seed 1, under a minute
    difftest/run.sh 1 2 3 4 5  # a few minutes

Built with the address and undefined-behaviour sanitizers. The two files are held in memory and the drive is compared
with a model of what it should hold:

- random reads, writes, reverts, merges and re-openings, on a drive of four blocks and part of a fifth;
- a side file with too little room: a write that does not fit changes nothing;
- the power cut after every single sector write of a set of writes, a revert, a merge and a create (writes of several
  sectors reaching the medium first to last, and for writes and merges also last to first);
- single reads and writes that fail while the power stays on, with and without the write having landed;
- wrong, damaged and random headers, footers and tables, with the checksums wrong and made right: every access must stay
  inside the two files, and the parent is written only by a merge.

It also builds the layer for big-endian aarch64 without a C library, where that compiler is installed. `qemu-img` is
only asked whether the file parses: its VHD driver does not do differencing disks (it reports no parent).

## windows.ps1 (Windows, no administrator)

    pwsh difftest\windows.ps1

Asks Windows' own VHD code (`virtdisk.dll`, through `vdisk.ps1`) to open checkpoints the layer wrote, find their
parents, and merge them, and compares the merged parent with what the layer read. Needs WSL with gcc.

Not covered: attaching a checkpoint in Windows and writing to it there, then using it on the machine again.

## What is assumed of the stick

A sector is written whole or not at all, and writes reach the medium in the order they were made. A stick that keeps
writes in a volatile cache and reorders them would break the second.
