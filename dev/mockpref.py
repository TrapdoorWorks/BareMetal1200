"""Mock-up only, run on the copy in /tmp/bm: a "Preferred interface" radio above two plain sections."""
p = '/tmp/bm/h6/floppy_h6.c'
s = open(p, encoding='utf-8').read()
a = s.index('        int air = wifi_picked();\n')
b = s.index('        int right = BOX_X + 710;\n', a)
part = s[a:b]


def rep(old, new):
    global part
    assert part.count(old) == 1, old
    part = part.replace(old, new)


# the lower rows first, so that no new position is moved twice
for old, new in (('472', '514'), ('448', '490'), ('424', '466'), ('398', '430'), ('364', '396'), ('302', '334'),
                 ('264', '296'), ('230', '262'), ('160', '194'), ('128', '162')):
    part = part.replace('BOX_Y + %s,' % old, 'BOX_Y + %s,' % new)
rep('        radio(tv, x, BOX_Y + 100, "Ethernet", !air, AT_ETHER);\n',
    '        text(tv, x, BOX_Y + 100, 220, "Preferred interface", 1, INK, PANEL);\n'
    '        radio(tv, x + 230, BOX_Y + 100, "Ethernet", !air, AT_ETHER);\n'
    '        radio(tv, x + 390, BOX_Y + 100, "Wi-Fi", air, AT_AIR);\n'
    '        text(tv, x, BOX_Y + 134, 300, "Ethernet", 1, INK, PANEL);\n')
rep('        radio(tv, x, BOX_Y + 202, "Wi-Fi", air, AT_AIR);\n',
    '        text(tv, x, BOX_Y + 232, 160, "Wi-Fi", 1, INK, PANEL);\n')
rep('text(tv, x + 180, BOX_Y + 202,', 'text(tv, x + 180, BOX_Y + 232,')
open(p, 'w', encoding='utf-8').write(s[:a] + part + s[b:])
