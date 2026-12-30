#!/bin/sh
# The settings screen test (floppytest) on copies with Unix line ends; pictures into netpics/.
. "$(dirname "$0")/env.sh"
rm -rf /tmp/bm $LB/netpics
mkdir -p /tmp/bm/aga/machine $LB/netpics
cd $BM || exit 1
cp -r h6 floppytest /tmp/bm/
cp -r aga/machine/core /tmp/bm/aga/machine/
find /tmp/bm -type f \( -name "*.[ch]" -o -name "*.sh" -o -name "*.patch" \) -exec sed -i "s/\r$//" {} +
[ "$1" = mock ] && sed -i "s/^void ecm_h6_stats.*/void ecm_h6_stats(struct ecm_h6_stats *s) { memset(s, 0, sizeof *s); s->present = !odd_wifi; s->link = !odd_wifi; s->down_mbps = 1000; memcpy(s->mac, \"\\x00\\xe0\\x4c\\x27\\x1d\\x80\", 6); }/" /tmp/bm/floppytest/screen.c
python3 -I $DEV/mockpref.py || exit 1
timeout 500 sh /tmp/bm/floppytest/run.sh $LB/netpics > /tmp/bm/out.txt 2>&1
echo "status $?"
tail -25 /tmp/bm/out.txt
