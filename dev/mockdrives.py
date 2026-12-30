"""Picture only, on the copy in /tmp/bm: two made-up configurations on the Configs page."""
p = '/tmp/bm/h6/floppy_h6.c'
s = open(p, encoding='utf-8').read()
a = '    box(tv, left, top_y, left_w, 30 + TABLE_ROWS * ROW_H + 8, FIELD, 1);\n'
assert s.count(a) == 1
s = s.replace('return config_count && usb_h6_disk_sectors();', 'return 1;')
s = s.replace('"Plug in a USB drive to add or change these"', '""')
s = s.replace(a, '''    static char mock_done;
    {
        (void)mock_done;
        config_count = 2; config_chosen = 1;
        configs[0][0] = 0;
        put_text(configs[0], sizeof configs[0], "Workbench");
        configs[1][0] = 0;
        put_text(configs[1], sizeof configs[1], "Games");
        name_edit("Games");
        edit.kickstart[0] = 0;
        put_text(edit.kickstart, sizeof edit.kickstart, "roms/kick31.rom");
        edit.floppydrives = 3;
        edit.df0[0] = 0;
        put_text(edit.df0, sizeof edit.df0, "floppies/Turrican II disk 1.adf");
        edit.df1[0] = 0;
        put_text(edit.df1, sizeof edit.df1, "floppies/Turrican II disk 2.adf");
    }
''' + a)
open(p, 'w', encoding='utf-8').write(s)
t = '/tmp/bm/floppytest/screen.c'
s = open(t, encoding='latin-1').read()
s = s.replace('click(540, 112);            /* its tab */', 'click(173, 112);\n    picture("configs");\n    click(540, 112);            /* its tab */', 1)
open(t, 'w', encoding='latin-1').write(s)
