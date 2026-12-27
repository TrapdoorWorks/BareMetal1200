/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A small FTP server (RFC 959, 2428, 3659): one client at a time, passive mode only, no TLS. ftp_poll() is called from
 * a loop that has other things to do, so it never waits, and each call does a bounded amount: one command, or one
 * buffer of a transfer.
 *
 * An upload ends, in this protocol, when the data connection closes, and a client that is killed closes it too. So the
 * file is only given its name half a second later, and not if by then the control connection has closed or ABOR has
 * come; a connection that is reset, or goes quiet, gives it up at once. A client that says ALLO is held to that size.
 */

#include <stdint.h>

#include "ftp.h"

#define LOGIN_MS        30000u          /* to say the password */
#define IDLE_MS         300000u         /* nothing from the client, no transfer */
#define DATA_MS         30000u          /* for the data connection to be made */
#define STALL_MS        60000u          /* a transfer that does not move */
#define COMMIT_MS       500u            /* between the end of an upload and its name */
#define LOCKED_MS       60000u
#define TRIES           5
#define LIST_STEP       16              /* names in one step */

enum { NONE, LIST, NLST, MLSD, RETR, STOR };

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

static void copy(void *to, const void *from, uint32_t n)
{
    uint8_t *t = to;
    const uint8_t *s = from;
    while (n--)
        *t++ = *s++;
}

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
}

static int same_word(const char *a, const char *b)
{
    while (*a && upper(*a) == upper(*b))
        a++, b++;
    return !*a && !*b;
}

/* ---- text ---- */

typedef struct {
    char *to;
    uint32_t at, most;
} text_t;

static void add(text_t *t, const char *s)
{
    while (*s && t->at < t->most)
        t->to[t->at++] = *s++;
}

/* at least `wide` digits */
static void add_number(text_t *t, uint64_t v, int wide)
{
    char d[24];
    int n = 0;

    do
        d[n++] = (char)('0' + v % 10);
    while ((v /= 10) || n < wide);
    while (n && t->at < t->most)
        t->to[t->at++] = d[--n];
}

static void say_start(ftp_t *f, text_t *t)
{
    if (f->out_at == f->out_length)
        f->out_at = f->out_length = 0;
    t->to = f->out;
    t->at = f->out_length;
    t->most = sizeof f->out - 2;
}

static void say_end(ftp_t *f, text_t *t)
{
    t->to[t->at++] = '\r';
    t->to[t->at++] = '\n';
    f->out_length = t->at;
}

static void say(ftp_t *f, int code, const char *text)
{
    text_t t;

    say_start(f, &t);
    add_number(&t, (uint64_t)code, 3);
    add(&t, " ");
    add(&t, text);
    say_end(f, &t);
}

static void stamp(text_t *t, const ftp_info_t *i)
{
    add_number(t, i->year, 4);
    add_number(t, i->month, 2);
    add_number(t, i->day, 2);
    add_number(t, i->hour, 2);
    add_number(t, i->minute, 2);
    add_number(t, i->second, 2);
}

static void facts(text_t *t, const ftp_info_t *i)
{
    add(t, i->directory ? "type=dir;" : "type=file;size=");
    if (!i->directory) {
        add_number(t, i->size, 1);
        add(t, ";");
    }
    add(t, "modify=");
    stamp(t, i);
    add(t, "; ");
}

static void entry_line(text_t *t, int how, const char *name, const ftp_info_t *i)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

    if (how == LIST) {
        add(t, i->directory ? "drwxr-xr-x" : i->readonly ? "-r--r--r--" : "-rw-r--r--");
        add(t, " 1 a1200 a1200 ");
        add_number(t, i->size, 1);
        add(t, " ");
        int m = i->month >= 1 && i->month <= 12 ? i->month - 1 : 0;
        char month[4] = { months[3 * m], months[3 * m + 1], months[3 * m + 2], 0 };
        add(t, month);
        add(t, " ");
        add_number(t, i->day ? i->day : 1, 2);
        add(t, "  ");
        add_number(t, i->year, 4);
        add(t, " ");
    } else if (how == MLSD) {
        facts(t, i);
    }
    add(t, name);
    add(t, "\r\n");
}

/* ---- paths ---- */

/* arg seen from cwd, tidied into out: 0, or -1. There is no way above "/" */
static int resolve(const char *cwd, const char *arg, char *out)
{
    uint32_t n = 0;

    if (*arg != '/')
        for (; cwd[n] && !(n == 0 && !cwd[1]); n++)     /* "/" alone is kept as nothing */
            out[n] = cwd[n];
    while (*arg) {
        uint32_t m = 0;
        while (arg[m] && arg[m] != '/') {
            if ((uint8_t)arg[m] < 32 || arg[m] == 127 || arg[m] == '\\')
                return -1;
            m++;
        }
        if (m == 2 && arg[0] == '.' && arg[1] == '.') {
            while (n && out[--n] != '/')
                ;
        } else if (m && !(m == 1 && arg[0] == '.')) {
            if (n + 1 + m > FTP_PATH_MOST)
                return -1;
            out[n++] = '/';
            copy(out + n, arg, m);
            n += m;
        }
        arg += m;
        while (*arg == '/')
            arg++;
    }
    if (!n)
        out[n++] = '/';
    out[n] = 0;
    return 0;
}

static int same_folder(const char *a, const char *b)
{
    uint32_t na = length_of(a), nb = length_of(b);

    while (na && a[na - 1] != '/')
        na--;
    while (nb && b[nb - 1] != '/')
        nb--;
    if (na != nb)
        return 0;
    while (na--)
        if (upper(a[na]) != upper(b[na]))
            return 0;
    return 1;
}

/* ---- connections ---- */

static void data_close(ftp_t *f, int reset)
{
    if (f->data >= 0)
        f->net->close(f->data, reset);
    f->data = -1;
    f->passive = 0;
}

/* the transfer is over, well or not; nothing is said */
static void transfer_stop(ftp_t *f, int reset)
{
    const char *why;

    if (f->transfer == STOR)
        f->fs->write_abort();
    if (f->transfer == RETR)
        f->fs->read_close(&why);
    f->transfer = NONE;
    f->expected = 0;
    f->length = f->at = 0;
    f->activity = f->now;
    data_close(f, reset);
}

static void transfer_fail(ftp_t *f, int code, const char *why)
{
    transfer_stop(f, 1);
    say(f, code, why);
}

static void drop(ftp_t *f)
{
    if (f->control < 0)
        return;
    transfer_stop(f, 1);
    f->net->close(f->control, 0);
    f->control = -1;
}

static void greet(ftp_t *f, int s, uint32_t ip)
{
    f->control = s;
    f->peer = ip;
    f->logged = f->quitting = f->rebooting = f->rename_given = f->tried = 0;
    f->ascii = 1;
    f->expected = 0;
    f->cwd[0] = '/';
    f->cwd[1] = 0;
    f->line_length = f->out_length = f->out_at = 0;
    f->transfer = NONE;
    f->passive = 0;
    f->activity = f->now;
    say(f, 220, "BareMetal1200 FTP");
}

static void refuse(ftp_t *f, int s, const char *text)
{
    f->net->send(s, text, length_of(text));
    f->net->close(s, 0);
}

/*
 * A client that has closed and come again at once: its close may have arrived since the control connection was last
 * read, so read all there is before turning the new one away. 1 if the old one has gone, and is dropped
 */
static int gone(ftp_t *f)
{
    while (f->line_length < sizeof f->line) {
        int n = f->net->recv(f->control, f->line + f->line_length, (uint32_t)sizeof f->line - f->line_length);
        if (n > 0)
            f->line_length += (uint32_t)n;
        else if (n == FTP_AGAIN)
            break;
        else {
            drop(f);
            return 1;
        }
    }
    return 0;
}

static void accept_control(ftp_t *f)
{
    uint32_t ip = 0;
    int s = f->net->accept(f->listener, &ip);

    if (s == FTP_AGAIN)
        return;
    if (s < 0) {                        /* the listener is no good any more: open it again */
        f->net->close(f->listener, 1);
        f->listener = -1;
        return;
    }
    if (f->locked && f->now - f->locked_at < LOCKED_MS)
        refuse(f, s, "421 Locked after wrong passwords, try again in a minute\r\n");
    else if (f->control >= 0 && !gone(f))
        refuse(f, s, "421 One client at a time\r\n");
    else {
        f->locked = 0;
        greet(f, s, ip);
    }
}

/* only one that the control connection's own address makes, and only when one has been asked for */
static void accept_data(ftp_t *f)
{
    uint32_t ip = 0;
    int s = f->net->accept(f->data_listener, &ip);

    if (s == FTP_AGAIN)
        return;
    if (s < 0) {
        f->net->close(f->data_listener, 1);
        f->data_listener = -1;
        return;
    }
    if (f->control >= 0 && f->passive && f->data < 0 && ip == f->peer) {
        f->data = s;
        f->progress = f->now;
    } else {
        f->net->close(s, 1);
    }
}

static int open_listener(ftp_t *f, uint16_t port)
{
    int s = f->net->socket();

    if (s < 0)
        return -1;
    if (f->net->bind(s, port) < 0 || f->net->listen(s, 2) < 0) {
        f->net->close(s, 1);
        return -1;
    }
    return s;
}

/* ---- commands ---- */

static void passive(ftp_t *f, int extended)
{
    uint32_t ip = 0, s;
    text_t t;

    data_close(f, 1);
    /* whatever is waiting on the data port is from before */
    for (int i = 0; i < 4; i++) {
        uint32_t from;
        int old = f->net->accept(f->data_listener, &from);
        if (old < 0)
            break;
        s = (uint32_t)old;
        f->net->close((int)s, 1);
    }
    if (!extended && f->net->local_ip(f->control, &ip)) {
        say(f, 425, "No address");
        return;
    }
    f->passive = 1;
    say_start(f, &t);
    if (extended) {
        add(&t, "229 Entering Extended Passive Mode (|||");
        add_number(&t, f->data_port, 1);
        add(&t, "|)");
    } else {
        add(&t, "227 Entering Passive Mode (");
        for (int i = 24; i >= 0; i -= 8) {
            add_number(&t, ip >> i & 255, 1);
            add(&t, ",");
        }
        add_number(&t, f->data_port >> 8, 1);
        add(&t, ",");
        add_number(&t, f->data_port & 255, 1);
        add(&t, ")");
    }
    say_end(f, &t);
}

static void transfer_start(ftp_t *f, int what)
{
    f->transfer = what;
    if (what != STOR)
        f->expected = 0;
    f->length = f->at = 0;
    f->data_end = 0;
    f->received = 0;
    f->progress = f->now;
    say(f, 150, "Opening the data connection");
}

static void list(ftp_t *f, int what, const char *path)
{
    const char *why = "failed";
    ftp_info_t info;

    if (!f->passive) {
        say(f, 425, "Use PASV or EPSV first");
        return;
    }
    int r = f->fs->stat(path, &info, &why);
    if (!r && info.directory)
        r = f->fs->dir_open(path, &why);
    else if (!r && what == MLSD)
        r = 550, why = "not a folder";
    if (r) {
        data_close(f, 1);
        say(f, r, why);
        return;
    }
    copy(f->listed, path, length_of(path) + 1);
    transfer_start(f, what);
    if (!info.directory) {              /* LIST of a file: that one line */
        text_t t = { (char *)f->buffer, 0, FTP_BUFFER };
        const char *name = path;
        for (const char *p = path; *p; p++)
            if (*p == '/')
                name = p + 1;
        entry_line(&t, what, name, &info);
        f->length = t.at;
        f->data_end = 1;
    }
}

/* a command with a path: the reply for it */
static void on_path(ftp_t *f, const char *command, const char *arg)
{
    char path[FTP_PATH_MOST + 1];
    const char *why = "failed";
    ftp_info_t info;
    int r;

    if (resolve(f->cwd, arg, path)) {
        data_close(f, 1);
        say(f, 553, "That path cannot be used");
        return;
    }
    if (same_word(command, "CWD")) {
        r = f->fs->stat(path, &info, &why);
        if (!r && !info.directory)
            r = 550, why = "not a folder";
        if (!r)
            copy(f->cwd, path, length_of(path) + 1);
        say(f, r ? r : 250, r ? why : "OK");
    } else if (same_word(command, "SIZE") || same_word(command, "MDTM")) {
        r = f->fs->stat(path, &info, &why);
        if (!r && info.directory)
            r = 550, why = "that is a folder";
        if (r) {
            say(f, r, why);
            return;
        }
        text_t t;
        say_start(f, &t);
        add(&t, "213 ");
        if (same_word(command, "SIZE"))
            add_number(&t, info.size, 1);
        else
            stamp(&t, &info);
        say_end(f, &t);
    } else if (same_word(command, "MLST")) {
        r = f->fs->stat(path, &info, &why);
        if (r) {
            say(f, r, why);
            return;
        }
        text_t t;
        say_start(f, &t);
        add(&t, "250-Listing\r\n ");
        facts(&t, &info);
        add(&t, path);
        add(&t, "\r\n250 End");
        say_end(f, &t);
    } else if (same_word(command, "RETR")) {
        uint64_t size;
        if (!f->passive) {
            say(f, 425, "Use PASV or EPSV first");
            return;
        }
        r = f->fs->read_open(path, &size, &why);
        if (r) {
            data_close(f, 1);
            say(f, r, why);
        } else {
            transfer_start(f, RETR);
        }
    } else if (same_word(command, "STOR")) {
        if (!f->passive) {
            say(f, 425, "Use PASV or EPSV first");
        } else if (f->ascii) {
            data_close(f, 1);
            say(f, 550, "Set binary mode first (TYPE I)");
        } else if ((r = f->fs->write_open(path, &why))) {
            data_close(f, 1);
            say(f, r, why);
        } else {
            transfer_start(f, STOR);
        }
    } else if (same_word(command, "DELE")) {
        r = f->fs->remove(path, &why);
        say(f, r ? r : 250, r ? why : "Deleted");
    } else if (same_word(command, "MKD") || same_word(command, "XMKD")) {
        r = f->fs->make_dir(path, &why);
        say(f, r ? r : 257, r ? why : "Made");
    } else if (same_word(command, "RMD") || same_word(command, "XRMD")) {
        r = f->fs->remove_dir(path, &why);
        say(f, r ? r : 250, r ? why : "Removed");
    } else if (same_word(command, "RNFR")) {
        r = f->fs->stat(path, &info, &why);
        if (!r) {
            copy(f->from, path, length_of(path) + 1);
            f->rename_given = 2;            /* this command and the next */
        }
        say(f, r ? r : 350, r ? why : "To what?");
    } else {                                /* RNTO */
        if (!f->rename_given)
            say(f, 503, "RNFR first");
        else if (!same_folder(f->from, path))
            say(f, 553, "A rename stays in its folder");
        else {
            r = f->fs->rename(f->from, path, &why);
            say(f, r ? r : 250, r ? why : "Renamed");
        }
        f->rename_given = 0;
    }
}

static int password_right(ftp_t *f, const char *given)
{
    return h6_password_right(&f->password, given);
}

static void command(ftp_t *f, char *line)
{
    char *arg = line;

    while (*arg && *arg != ' ')
        arg++;
    if (*arg)
        *arg++ = 0;
    if (f->rename_given)
        f->rename_given--;

    if (same_word(line, "USER")) {
        f->logged = 0;
        f->tried = 1;
        say(f, 331, "Password please");
    } else if (same_word(line, "PASS")) {
        if (!f->tried) {
            say(f, 503, "USER first");
        } else if (!f->password.rounds && !f->password.key_rounds) {
            say(f, 530, "No password set: set one on the Machine tab");
        } else if (password_right(f, arg)) {
            f->logged = 1;
            f->fails = 0;
            say(f, 230, "Logged in");
        } else if (++f->fails >= TRIES) {
            f->fails = 0;
            f->locked = 1;
            f->locked_at = f->now;
            f->logged = 0;
            f->quitting = 1;
            say(f, 421, "Too many wrong passwords");
        } else {
            f->logged = 0;
            say(f, 530, "Wrong password");
        }
    } else if (same_word(line, "QUIT")) {
        f->quitting = 1;
        say(f, 221, "Bye");
    } else if (same_word(line, "NOOP")) {
        say(f, 200, "OK");
    } else if (same_word(line, "SYST")) {
        say(f, 215, "UNIX Type: L8");
    } else if (same_word(line, "FEAT")) {
        text_t t;
        say_start(f, &t);
        add(&t, "211-Features:\r\n EPSV\r\n PASV\r\n SIZE\r\n MDTM\r\n MLST type*;size*;modify*;\r\n UTF8\r\n211 End");
        say_end(f, &t);
    } else if (same_word(line, "AUTH")) {
        say(f, 502, "No TLS here");
    } else if (!f->logged) {
        say(f, 530, "Log in first");
    } else if (same_word(line, "TYPE")) {
        char t = upper(arg[0]);
        if (t == 'A' || t == 'I' || t == 'L') {
            f->ascii = t == 'A';
            say(f, 200, "OK");
        } else {
            say(f, 504, "A or I");
        }
    } else if (same_word(line, "MODE")) {
        say(f, upper(arg[0]) == 'S' ? 200 : 504, "Stream mode only");
    } else if (same_word(line, "STRU")) {
        say(f, upper(arg[0]) == 'F' ? 200 : 504, "File structure only");
    } else if (same_word(line, "OPTS")) {
        say(f, 200, "OK");
    } else if (same_word(line, "PWD") || same_word(line, "XPWD")) {
        text_t t;
        say_start(f, &t);
        add(&t, "257 \"");
        for (const char *p = f->cwd; *p; p++) {
            char one[2] = { *p, 0 };
            add(&t, one);
            if (*p == '"')
                add(&t, one);
        }
        add(&t, "\"");
        say_end(f, &t);
    } else if (same_word(line, "CDUP") || same_word(line, "XCUP")) {
        on_path(f, "CWD", "..");
    } else if (same_word(line, "CWD") || same_word(line, "XCWD")) {
        on_path(f, "CWD", *arg ? arg : "/");
    } else if (same_word(line, "PASV")) {
        passive(f, 0);
    } else if (same_word(line, "EPSV")) {
        if (same_word(arg, "ALL"))
            say(f, 200, "OK");
        else
            passive(f, 1);
    } else if (same_word(line, "PORT") || same_word(line, "EPRT")) {
        say(f, 502, "Passive mode only");
    } else if (same_word(line, "LIST") || same_word(line, "NLST") || same_word(line, "MLSD")) {
        char path[FTP_PATH_MOST + 1];
        while (*arg == '-') {               /* "ls" options some clients add */
            while (*arg && *arg != ' ')
                arg++;
            while (*arg == ' ')
                arg++;
        }
        if (resolve(f->cwd, arg, path)) {
            data_close(f, 1);
            say(f, 553, "That path cannot be used");
        } else {
            list(f, same_word(line, "LIST") ? LIST : same_word(line, "NLST") ? NLST : MLSD, path);
        }
    } else if (same_word(line, "ALLO")) {
        uint64_t size = 0;
        const char *p = arg;
        while (*p >= '0' && *p <= '9' && size < 1ull << 40)
            size = size * 10 + (uint64_t)(*p++ - '0');
        f->expected = size;
        say(f, 200, "OK");
    } else if (same_word(line, "REST")) {
        if (arg[0] == '0' && !arg[1])
            say(f, 350, "OK");
        else
            say(f, 502, "No resuming: send the whole file");
    } else if (same_word(line, "ABOR")) {
        data_close(f, 1);
        say(f, 226, "Nothing to abort");
    } else if (same_word(line, "SITE")) {
        const char *why = "not now";
        if (!same_word(arg, "REBOOT") || !f->fs->reboot || !f->fs->reboot_check) {
            say(f, 502, "Not known");
        } else {
            int r = f->fs->reboot_check(&why);
            if (r) {
                say(f, r, why);
            } else {
                f->rebooting = 1;
                say(f, 200, "Restarting");
            }
        }
    } else if (same_word(line, "CWD") || same_word(line, "SIZE") || same_word(line, "MDTM") ||
               same_word(line, "MLST") || same_word(line, "RETR") || same_word(line, "STOR") ||
               same_word(line, "DELE") || same_word(line, "MKD") || same_word(line, "XMKD") ||
               same_word(line, "RMD") || same_word(line, "XRMD") || same_word(line, "RNFR") ||
               same_word(line, "RNTO")) {
        if (!*arg && !same_word(line, "MLST"))
            say(f, 501, "Which?");
        else
            on_path(f, line, arg);
        if (same_word(line, "STOR"))
            f->expected = f->transfer == STOR ? f->expected : 0;
    } else {
        say(f, 502, "Not known");
    }
}

/*
 * The first whole line of what has come, telnet's signals taken out: its length with the end, 0 if there is none yet.
 * out gets the text ("" also for a line with a zero byte in it, which is then answered as unknown)
 */
static uint32_t next_line(const ftp_t *f, char *out)
{
    uint32_t n = 0, m = 0;
    int zero = 0;

    while (n < f->line_length && f->line[n] != '\n' && f->line[n] != '\r')
        n++;
    if (n == f->line_length)
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)f->line[i];
        if (c == 0xff) {                /* IAC and what follows */
            i++;
            continue;
        }
        if (c >= 0xf0 && !m)            /* the rest of one that came out of band */
            continue;
        zero |= !c;
        out[m++] = (char)c;
    }
    out[zero ? 0 : m] = 0;
    return n + 1;
}

static void consume(ftp_t *f, uint32_t n)
{
    f->line_length -= n;
    copy(f->line, f->line + n, f->line_length);
}

static void commands(ftp_t *f)
{
    char line[sizeof f->line];

    for (;;) {
        uint32_t n = next_line(f, line);
        if (!n) {
            if (f->line_length == sizeof f->line) {     /* a line without an end */
                f->quitting = 1;
                say(f, 500, "Too long");
            }
            return;
        }
        if (!line[0] && n == 1) {       /* the LF of a CR LF */
            consume(f, n);
            continue;
        }
        f->activity = f->now;
        if (f->transfer == NONE) {
            consume(f, n);
            command(f, line);
            return;
        }
        /* during a transfer only these are looked at; anything else waits for it to end */
        if (same_word(line, "ABOR")) {
            consume(f, n);
            transfer_fail(f, 426, "Aborted");
            say(f, 226, "Done");
        } else if (same_word(line, "NOOP")) {
            consume(f, n);
            say(f, 200, "OK");
        } else if (same_word(line, "SITE REBOOT")) {
            consume(f, n);
            say(f, 450, "A transfer is in progress");
        } else if (same_word(line, "QUIT") && !(f->transfer == STOR && f->data_end)) {
            consume(f, n);
            transfer_fail(f, 426, "Aborted");
            f->quitting = 1;
            say(f, 221, "Bye");
        }
        return;
    }
}

/* ---- transfers ---- */

static void step_list(ftp_t *f)
{
    if (f->at == f->length && !f->data_end) {
        text_t t = { (char *)f->buffer, 0, FTP_BUFFER };
        char name[FTP_NAME_MOST];
        ftp_info_t info;
        for (int i = 0; i < LIST_STEP && t.at + FTP_NAME_MOST + 100 < FTP_BUFFER; i++) {
            int r = f->fs->dir_next(name, &info);
            if (r < 0) {
                transfer_fail(f, 451, "The stick could not be read");
                return;
            }
            if (!r) {
                f->data_end = 1;
                break;
            }
            entry_line(&t, f->transfer, name, &info);
        }
        f->length = t.at;
        f->at = 0;
        f->progress = f->now;
    }
    if (f->at < f->length) {
        int n = f->net->send(f->data, f->buffer + f->at, f->length - f->at);
        if (n > 0) {
            f->at += (uint32_t)n;
            f->progress = f->now;
        } else if (n < 0 && n != FTP_AGAIN) {
            transfer_fail(f, 426, "The data connection broke");
        }
    } else if (f->data_end) {
        f->transfer = NONE;
        f->activity = f->now;
        data_close(f, 0);
        say(f, 226, "Done");
    }
}

static void step_retr(ftp_t *f)
{
    if (f->at == f->length) {
        int32_t n = f->fs->read(f->buffer, FTP_BUFFER);
        if (n < 0) {
            transfer_fail(f, 451, "The stick could not be read");
            return;
        }
        if (!n) {
            const char *why = "failed";
            int r = f->fs->read_close(&why);
            f->transfer = NONE;
            f->activity = f->now;
            data_close(f, r != 0);
            say(f, r ? r : 226, r ? why : "Done");
            return;
        }
        f->length = (uint32_t)n;
        f->at = 0;
    }
    int n = f->net->send(f->data, f->buffer + f->at, f->length - f->at);
    if (n > 0) {
        f->at += (uint32_t)n;
        f->progress = f->now;
    } else if (n < 0 && n != FTP_AGAIN) {
        transfer_fail(f, 426, "The data connection broke");
    }
}

static void step_stor(ftp_t *f)
{
    const char *why = "failed";

    if (!f->data_end && f->length < FTP_BUFFER) {
        int n = f->net->recv(f->data, f->buffer + f->length, FTP_BUFFER - f->length);
        if (n > 0) {
            f->length += (uint32_t)n;
            f->received += (uint32_t)n;
            f->progress = f->now;
        } else if (!n) {
            f->data_end = 1;
            f->ended = f->now;
        } else if (n != FTP_AGAIN) {
            transfer_fail(f, 426, "The data connection broke: nothing saved");
            return;
        }
    }
    if (f->length == FTP_BUFFER || (f->data_end && f->length)) {
        int r = f->fs->write(f->buffer, f->length, &why);
        f->length = 0;
        if (r)
            transfer_fail(f, r, why);
        return;
    }
    if (!f->data_end || f->now - f->ended < COMMIT_MS)
        return;
    if (f->expected && f->received != f->expected) {
        f->expected = 0;
        transfer_fail(f, 426, "Not the size that was announced: nothing saved");
        return;
    }
    f->expected = 0;
    int r = f->fs->write_end(&why);
    f->transfer = NONE;
    f->activity = f->now;
    data_close(f, r != 0);
    say(f, r ? r : 226, r ? why : "Saved");
}

static void step(ftp_t *f)
{
    if (f->data < 0) {
        if (f->now - f->progress >= DATA_MS)
            transfer_fail(f, 425, "No data connection");
        return;
    }
    if (!(f->transfer == STOR && f->data_end) && f->now - f->progress >= STALL_MS) {
        transfer_fail(f, 426, "The transfer stopped: given up");
        return;
    }
    if (f->transfer == STOR)
        step_stor(f);
    else if (f->transfer == RETR)
        step_retr(f);
    else
        step_list(f);
}

/* ---- */

void ftp_start(ftp_t *f, const ftp_net_t *net, const ftp_fs_t *fs, const h6_password_t *password, uint16_t port,
               uint16_t data_port)
{
    for (uint32_t i = 0; i < sizeof *f; i++)
        ((uint8_t *)f)[i] = 0;
    f->net = net;
    f->fs = fs;
    f->port = port;
    f->data_port = data_port;
    f->password = *password;
    f->listener = f->data_listener = f->control = f->data = -1;
}

void ftp_stop(ftp_t *f)
{
    if (!f->net)
        return;
    drop(f);
    if (f->listener >= 0)
        f->net->close(f->listener, 0);
    if (f->data_listener >= 0)
        f->net->close(f->data_listener, 0);
    f->listener = f->data_listener = f->data = -1;
    f->net = 0;
}

int ftp_uploading(const ftp_t *f)
{
    return f->transfer == STOR;
}

void ftp_poll(ftp_t *f, uint32_t now_ms)
{
    f->now = now_ms;
    if (!f->net)
        return;
    if (f->listener < 0 || f->data_listener < 0) {
        if (f->retry && now_ms - f->retry < 1000)
            return;
        f->retry = now_ms | 1;
        if (f->listener < 0)
            f->listener = open_listener(f, f->port);
        if (f->data_listener < 0)
            f->data_listener = open_listener(f, f->data_port);
        if (f->listener < 0 || f->data_listener < 0)
            return;
    }
    if (f->locked && now_ms - f->locked_at >= LOCKED_MS)
        f->locked = 0;
    /*
     * The control connection first: a client that has gone must be seen before its upload is taken as whole, and
     * before one that comes again at once is turned away
     */
    if (f->control >= 0 && f->line_length < sizeof f->line) {
        int n = f->net->recv(f->control, f->line + f->line_length, (uint32_t)sizeof f->line - f->line_length);
        if (n > 0)
            f->line_length += (uint32_t)n;
        else if (n != FTP_AGAIN)
            drop(f);
    }
    accept_control(f);
    if (f->listener < 0)
        return;
    accept_data(f);
    if (f->control < 0 || f->data_listener < 0)
        return;
    if (f->out_at < f->out_length) {
        int n = f->net->send(f->control, f->out + f->out_at, f->out_length - f->out_at);
        if (n > 0) {
            f->out_at += (uint32_t)n;
        } else if (n != FTP_AGAIN) {
            drop(f);
            return;
        }
        /* a client that reads nothing gets no more done for it */
        if (f->out_at < f->out_length) {
            if (now_ms - f->activity >= IDLE_MS)
                drop(f);
            return;
        }
    }
    if (f->rebooting) {
        f->rebooting = 0;
        f->fs->reboot();
        return;
    }
    if (f->quitting) {
        drop(f);
        return;
    }
    commands(f);
    if (f->quitting || f->out_length - f->out_at > sizeof f->out / 2)
        return;
    if (f->transfer != NONE) {
        step(f);
    } else if (now_ms - f->activity >= (f->logged ? IDLE_MS : LOGIN_MS)) {
        f->quitting = 1;
        say(f, 421, "Idle too long");
    }
}
