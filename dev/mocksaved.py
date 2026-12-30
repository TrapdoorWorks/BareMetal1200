"""Mock-up only, run on the copy in /tmp/bm: the network list with saved networks and Forget."""
p = '/tmp/bm/h6/floppy_h6.c'
s = open(p, encoding='utf-8').read()
a = s.index('static void draw_list(volatile uint32_t *tv)\n{')
b = s.index('\n}\n', a) + 3
s = s[:a] + '''static void draw_list(volatile uint32_t *tv)
{
    static const char *const rows[][4] = {
        { "HomeNet", "Saved", "good", "WPA2" }, { "Upstairs", "", "fair", "WPA2" },
        { "CoffeeShop", "", "fair", "open" }, { "OldRouter", "", "weak", "WEP" },
        { "Workshop", "Saved", "not in range", "" }, { "Friend's house", "Saved", "not in range", "" },
    };
    int left = TV_W / 2 - 340, top = TV_H / 2 - 225;

    spot_count = 0;
    dim(tv);
    box(tv, left, top, 680, 450, PANEL, 0);
    fill(tv, left + 2, top + 2, 676, 3, ACCENT);
    text(tv, left + 24, top + 22, 400, "Wi-Fi networks", 1, INK, PANEL);
    for (int i = 0; i < 6; i++) {
        int y = top + 66 + i * 40;
        int far = rows[i][3][0] == 0, on = far || same_text(rows[i][3], "WPA2");
        uint32_t ink = on && !far ? INK : FAINT, face = i == 0 ? ACCENT : PANEL;
        fill(tv, left + 16, y - 6, i == 0 || rows[i][1][0] ? 510 : 648, 34, face);
        text(tv, left + 24, y, 200, rows[i][0], 0, ink, face);
        text(tv, left + 240, y, 80, rows[i][1], 0, ink, face);
        text(tv, left + 340, y, 140, rows[i][2], 0, ink, face);
        text(tv, left + 470, y, 56, rows[i][3], 0, ink, face);
        if (rows[i][1][0])
            button(tv, left + 540, y - 4, 116, "Forget", 0, MACHINE, AT_UNSCAN);
    }
    text(tv, left + 24, top + 360, 630, "A saved network joins without typing.", 0, FAINT, PANEL);
    text(tv, left + 24, top + 384, 440, "Only WPA2 networks can be joined.", 0, FAINT, PANEL);
    button(tv, left + 476, top + 404, 180, "Close", 0, MACHINE, AT_UNSCAN);
}
''' + s[b:]
open(p, 'w', encoding='utf-8').write(s)
