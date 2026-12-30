# dev

Scripts used while developing: building in WSL, running in QEMU, and putting a build on a machine over the network. They
were written for one PC and one job at a time, and most expect files in the work folder that are not here (drive images,
ROMs). `env.sh` says where things are looked for.

| Script | Does |
|---|---|
| `build-local.sh [qemu]` | builds `Emu68.img` from the working tree, in WSL |
| `run-qemu.sh`, `run-qemu-net.sh` | starts a `qemu` build with a stick |
| `alltests.sh` | runs the repository's tests |
| `deploy.sh [host]` | uploads a build to a running machine over FTP and restarts it |
| `cfgtest/`, `*test*.sh`, `mock*` | one test of one thing each |

Unlike the tests in the folders above, these are not run by CI.
