# configwritetest

Tests `h6/config_write_h6.c`, which formats a configuration back out to text, together with `h6/config_h6.c`,
which parses it — a round-trip test: format a configuration, parse the result, and check it comes back
identical. Runs on the PC only, against a FAT32 image built in memory via `h6/share_h6.c`, same approach as
`configtest/`. What is written is also cross-checked against the U-Boot environment-reading model used there
(`uboot_get()`), and anything the writer refuses is additionally written out by hand (`plain_comes_back()`) to
confirm the parser really would reject it too, not just that the writer declined.

Covers:
- `h6_config_format`: round-tripping defaults and every path field (`kickstart`, `harddrive`, `df0`, `df1`,
  `shared`) with a table of values that must round-trip (embedded `#`, tabs, accented and non-ASCII bytes,
  `..a/b../...`, double slashes, shell metacharacters, `\r`) and a table that must be refused (leading/trailing
  whitespace, backslash, absolute or drive-letter paths, `..`, non-Latin-1 bytes, control characters, an
  unterminated field)
- every numeric/enum field (`stereo`, `chipmem`, `fastmem`, `z3mem`, `rtgmem`, `graphicscard`, `network`, `port0`, `port1`, `cpuspeed`, `floppyspeed`, `sharedreadonly`) swept
  across its full byte range to confirm the exact boundary of what is written versus refused
- the output buffer sized at every length from 0 up to one more than what's needed, checking the writer
  returns the right length or -1 and leaves the buffer empty on failure
- a fuzz pass (`fuzz_configurations()`, 200000 rounds by default) with randomised fields and awkward text
  fragments, round-tripped or confirmed refused both ways
- `h6_config_format_default`/`h6_config_default`: the `default.txt` name-selection round trip, a table of valid
  and invalid names, every single byte value 1-255 as the middle character of a 3-character name, the longest
  possible name, buffer-size sweeps, a further fuzz pass, and a full worked example (a `.cfg` file plus a
  `default.txt` pointing at it, read back end-to-end)

Run with `configwritetest/run.sh [output folder [fuzz rounds]]`. Compiles `test.c`, `h6/config_write_h6.c`,
`h6/config_h6.c` and `h6/share_h6.c` with gcc, sanitisers on. If an `aarch64-linux-gnu-gcc` is available, it
also cross-compiles `h6/config_write_h6.c` alone as big-endian/freestanding and checks it calls nothing but
`h6_config_parse`, `memcpy` and `memset`.
