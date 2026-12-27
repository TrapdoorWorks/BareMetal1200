# bsdtest

Tests `h6/bsd_h6.c`, the bsdsocket.library implementation, on a PC. `net_fake.c` stands in for a real network:
sockets only reach each other, at `127.x.x.x` and our own address `10.0.0.2`, with small buffers, connections
that take a moment to complete, and a couple of host names that resolve (one never does). This is a PC-only
regression test with no real network stack; nothing here runs on the H6 or talks to the outside world. The
contract both sides test against is `h6/net_host.h`.

`test.c` plays the Amiga side: memory is a plain array, a handful of tasks are simulated as structures with a
signal word, and the library call/retry/signal protocol that `bsdsocket.s` would drive is done here in C
(`start`/`step`/`finish`/`issue`).

Covers:
- the basics: DTableSize, bind/listen/accept, blocking and non-blocking accept and recv, MSG_PEEK, FIONREAD,
  SO_RCVTIMEO, GetPeerName, a socket closing under a blocked call, EBADF/EPIPE on the wrong descriptor
- larger transfers (MSG_WAITALL, partial non-blocking sends)
- connect: refused, timed out, already-in-progress, already-connected, and one that never answers and is cut
  off by Ctrl-C
- WaitSelect: a timeout, no timeout, a caller's own signal arriving while waiting, one already pending, Ctrl-C,
  a bad descriptor, and several sockets served round-robin (described as "a BBS's shape")
- passing a socket to another task/library instance: ReleaseCopy/ObtainSocket, dup2, a released socket that
  outlives the task that released it, and using a stale context after its owner is gone
- events/tags: SBTC_SIGEVENTMASK, SBTC_ERRNOLONGPTR/ERRNOSTRPTR, GetSocketEvents, FIOASYNC and
  SBTC_SIGIOMASK
- name/address calls: Inet_Addr, gethostbyname (immediate, pending-then-resolved, not found, cut off by
  Ctrl-C), Inet_NtoA, Inet_NetOf/LnaOf/MakeAddr, getservbyname/port, getprotobyname, gethostname, gethostid
- UDP send/receive between two sockets
- a fuzz pass (`test_noise`, 300000 rounds by default) that calls every function number with random and
  boundary arguments and pointers, under AddressSanitizer, to catch any read or write outside the Amiga's
  simulated memory

Run with `bsdtest/run.sh [rounds of noise]`. Compiles `test.c`, `net_fake.c` and `h6/bsd_h6.c` with gcc, with
the address and undefined-behaviour sanitisers.
