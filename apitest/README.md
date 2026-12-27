# apitest

Tests of the network API's portable part, `h6/api/`, on a PC, against a pretend machine.

    apitest/run.sh [output folder [fuzz rounds]]

Linux or WSL with gcc. It runs `test.c` with AddressSanitizer and UndefinedBehaviorSanitizer: the request reader, the
password lock, every call, mounting in pieces, the time limits, and 20000 rounds of noise. With `aarch64-linux-gnu-gcc`
it also builds `api.c` and `http.c` big-endian and freestanding. With node, `page_test.js` runs the web page's script
against a pretend browser.

Not tested here: sockets, the machine functions (`h6/api_h6.c`), and how the page looks in a real browser.

After changing `h6/api/page.html`, run `h6/api/mkpage.py` and commit `page_h6.h` with it.
