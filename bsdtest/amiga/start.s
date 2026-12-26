| SPDX-License-Identifier: GPL-2.0-only
| The first thing in the image: the boot block jumps here with exec in a6.
        .text
        jmp     _amiga_main
