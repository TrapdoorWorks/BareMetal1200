# configtest

Tests `h6/config_h6.c` on a PC: the `.cfg` file parser and the code that lists and loads configurations from a
stick. Runs on the PC only, against a FAT32 image built here in memory (one sector per cluster, every file in
one chain) via `h6/share_h6.c`.

What the parser accepts or computes is cross-checked against `uboot_get()`, a small model of U-Boot's own
`env import -t -r` (`himport_r()` in `lib/hashtable.c`), since the boot loader reads `kickstart=` and the other
paths the same way.

Covers:
- the parser: defaults, every recognised key (`network`, `cpuspeed`, `kickstart`, `harddrive`, `df0`, `df1`,
  `graphicscard`, `fastmem`, `stereo`, `port0`, `port1`), comments, CRLF and bare LF, a UTF-8 BOM, leading
  whitespace, trailing blanks, `=` inside a value, no trailing newline
- rejected input, each checked against its exact error message: stray spaces around `=`, unknown keys
  (including one truncated in the message), a value given twice, paths that start with `/`, use `C:`, use `..`
  or backslashes, non-Latin-1 bytes, out-of-range numeric values, binary/non-text content, a file over the
  size limit, a path over its length limit, and a short or absent error-message buffer
- a fuzz pass (`fuzz()`, 200000 rounds by default) building random text from a set of awkward fragments
  (`=`, `#`, `\`, BOM, non-ASCII bytes, …); whatever is accepted is cross-checked against U-Boot's reading,
  whatever is refused must leave an error message, all under AddressSanitizer with the buffer sized exactly to
  the text
- the stick: building a `baremetal/configs` folder with several `.cfg` files and other files to ignore
  (`notes.txt`, a `.cfg`-named folder, a dotfile), `h6_config_list`, `h6_config_load`, validation of paths
  against ROM/disk/hard-drive files actually on the stick (wrong size, encrypted ROM marker, not an `.adf`,
  growing VHD, missing rigid disk block, odd sector size, two drives naming the same file, and so on), and
  reading `default.txt` for the startup default, including malformed defaults
- the stick failing after any number of reads (`reads_until_failure`): every call either succeeds or leaves an
  error message, never a false success

Run with `configtest/run.sh [output folder [fuzz rounds]]`. Compiles `test.c`, `h6/config_h6.c` and
`h6/share_h6.c` with gcc, sanitisers on. If an `aarch64-linux-gnu-gcc` is available, it also cross-compiles
`h6/config_h6.c` alone as big-endian/freestanding (as Emu68 builds it) and checks it calls nothing but
`share_*`, `memcpy` and `memset`.
