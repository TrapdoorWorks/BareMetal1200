. "$(dirname "$0")/env.sh"
set -e
rm -rf ~/netc && mkdir -p ~/netc && cp -r $BM/h6/net $BM/h6/lwip $BM/h6/net_host.h ~/netc/
cd ~/netc; mkdir o; for f in net/net.c net/net_sock.c lwip/src/core/*.c lwip/src/core/ipv4/*.c lwip/src/apps/mdns/*.c lwip/src/apps/sntp/*.c; do aarch64-linux-gnu-gcc -mbig-endian -ffreestanding -O2 -Wall -Wextra -mgeneral-regs-only -Inet -Ilwip/src/include -I. -c $f -o o/$(basename $f .c).o 2>&1 | grep -E "error|net(_sock)?\.c.*warning" || true; done; ls o | wc -l
