# Picture only: draws a Details block into the /tmp copy of floppy_h6.c. The repository is not touched.
p = "/tmp/bm/h6/floppy_h6.c"
s = open(p, encoding="utf-8").read()


def rep(a, b):
    global s
    assert s.count(a) == 1, (a, s.count(a))
    s = s.replace(a, b)


rep("        int air = wifi_picked();",
    '        int air = 1;\n'
    '        wired.present = 0, eth = 0, radio_name = "802.11n WLAN Adapter 0bda:8176", air_ok = 1;')
rep('!usb_h6_wifi_present() || !air ? "" : h6_wifi_joined() ? "Connected." : h6_wifi_result();',
    '"New adapter, not yet tested.";')
rep('"SSID", ssid, AT_SSID', '"SSID", "HomeNet", AT_SSID')
rep('"Passphrase", passphrase, AT_PASS', '"Passphrase", "x", AT_PASS')
rep('        if ((eth && !eth_ok) || (radio_name && !air_ok)) {',
    '''        button(tv, x + 572, BOX_Y + 230, 100, "Details", 0, MACHINE, AT_JOIN);
    ''' + "        if ((eth && !eth_ok) || (radio_name && !air_ok)) {")
POPUP = '''        {
            static const char *const rows[][2] = {
                { "Adapter", "802.11n WLAN Adapter 0bda:8176" }, { "Firmware", "running, version 28.0" },
                { "Networks", "7 heard" }, { "Yours", "heard on channel 6, weak signal" },
                { "Join", "password step failed" }, { "Address", "none from the router" },
                { "Traffic", "sent 41, refused 0, received 0" }, { "Socket", "1" },
                { "Version", "BareMetal1200 0.1.0" },
            };
            int left = TV_W / 2 - 340, top = TV_H / 2 - 215;
            dim(tv);
            box(tv, left, top, 680, 430, PANEL, 0);
            fill(tv, left + 2, top + 2, 676, 3, ACCENT);
            text(tv, left + 24, top + 22, 400, "Wi-Fi details", 1, INK, PANEL);
            for (int i = 0; i < 9; i++) {
                text(tv, left + 24, top + 64 + i * 31, 120, rows[i][0], 0, FAINT, PANEL);
                text(tv, left + 160, top + 64 + i * 31, 490, rows[i][1], 0, INK, PANEL);
            }
            button(tv, left + 24, top + 376, 180, "Save report", 1, MACHINE, AT_JOIN);
            button(tv, left + 476, top + 376, 180, "Close", 0, MACHINE, AT_JOIN);
        }
'''
END = "    } else {\n        char zone[12], date[20];"
rep(END, POPUP + END)
open(p, "w", encoding="utf-8").write(s)
