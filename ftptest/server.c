/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/ftp_h6.c on a PC: its ns_* calls are real sockets, the stick is an image file, and what the rest of the machine
 * would answer is made up here. Port 21 becomes $FTPPORT (2121). usage: ftpserver image password [--init]
 *
 * Names with "inuse" in them are in use by the machine, those with "amigaopen" open on the Amiga; a file
 * "<image>.inuse" holds one more name (as a configuration has it) that is. $FTPHOME: the app's folder on the stick, instead
 * of baremetal. SIGUSR1 moves the clock on 400 seconds.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ftp_h6.h"
#include "log_h6.h"
#include "net.h"
#include "perf_h6.h"
#include "share_h6.h"
#include "store_h6.h"

static int image = -1, port_21 = 2121;
static uint32_t sectors;
static const char *image_name;
static volatile sig_atomic_t skipped, stopping;
static uint32_t written_limit = ~0u, written;

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (!count || lba >= sectors || count > sectors - lba)
        return -1;
    off_t at = (off_t)lba * 512;
    size_t n = (size_t)count * 512;
    if (!write)
        return pread(image, data, n, at) == (ssize_t)n ? 0 : -1;
    /* $FTPCUT: the power goes after so many sectors written */
    for (uint32_t i = 0; i < count; i++) {
        if (written++ >= written_limit)
            _exit(9);
        if (pwrite(image, (char *)data + 512 * i, 512, at + 512 * i) != 512)
            return -1;
    }
    return 0;
}

/* ---- the machine ---- */

uint32_t usb_h6_disk_sectors(void) { return sectors; }
int usb_h6_disk_flush(void) { return 0; }
int usb_h6_disk(uint32_t lba, uint32_t count, void *data, int write) { return raw(lba, count, data, write); }
void h6_wrote(void) { }
void h6_dosdir_changed(void) { }
int h6_dosdir_busy(const char *path) { return strcasestr(path, "amigaopen") != 0; }
int h6_ftp_screen_busy(void) { return 0; }
void h6_ftp_reboot(void) { puts("REBOOT"); fflush(stdout); }
int net_present(void) { return 1; }

int h6_ftp_in_use(const char *path)
{
    char name[600], more[512] = "";

    snprintf(name, sizeof name, "%s.inuse", image_name);
    FILE *f = fopen(name, "r");
    if (f) {
        if (fscanf(f, "%511[^\n]", more) != 1)
            more[0] = 0;
        fclose(f);
    }
    return strcasestr(path, "inuse") != 0 || (more[0] && !strcasecmp(path, more));
}

/* ---- net.h over the PC's sockets: a socket number is the descriptor ---- */

static int failed(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK ? -NS_EWOULDBLOCK : errno == ECONNRESET ? -NS_ECONNRESET :
           errno == EPIPE ? -NS_EPIPE : -NS_EINVAL;
}

static int ready_socket(int fd)
{
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

int ns_socket(int type)
{
    (void)type;
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    if (fd < 0)
        return -NS_EMFILE;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    return ready_socket(fd);
}

int ns_keep(int s) { (void)s; return 0; }
int ns_close(int s) { return close(s) ? -NS_EBADF : 0; }

int ns_bind(int s, uint32_t ip, uint16_t port)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port == 21 ? port_21 : port),
                             .sin_addr.s_addr = htonl(ip) };
    return bind(s, (void *)&a, sizeof a) ? -NS_EADDRINUSE : 0;
}

int ns_listen(int s, int backlog) { return listen(s, backlog) ? -NS_EINVAL : 0; }

int ns_accept(int s, uint32_t *ip, uint16_t *port)
{
    struct sockaddr_in a;
    socklen_t n = sizeof a;
    int fd = accept(s, (void *)&a, &n);
    if (fd < 0)
        return failed();
    *ip = ntohl(a.sin_addr.s_addr);
    *port = ntohs(a.sin_port);
    return ready_socket(fd);
}

int ns_send(int s, const void *data, uint32_t length)
{
    ssize_t n = send(s, data, length, MSG_NOSIGNAL);
    return n < 0 ? failed() : (int)n;
}

int ns_recv(int s, void *data, uint32_t length, int flags)
{
    (void)flags;
    ssize_t n = recv(s, data, length, 0);
    return n < 0 ? failed() : (int)n;
}

int ns_setopt(int s, int option, int value)
{
    if (option == NS_OPT_LINGER0) {
        struct linger l = { value, 0 };
        setsockopt(s, SOL_SOCKET, SO_LINGER, &l, sizeof l);
    }
    return 0;
}

int ns_getsockname(int s, uint32_t *ip, uint16_t *port)
{
    struct sockaddr_in a;
    socklen_t n = sizeof a;
    if (getsockname(s, (void *)&a, &n))
        return -NS_EBADF;
    *ip = ntohl(a.sin_addr.s_addr);
    *port = ntohs(a.sin_port);
    return 0;
}

/* ---- */

static void later(int sig) { (void)sig; skipped++; }
static void stop(int sig) { (void)sig; stopping = 1; }

int main(int argc, char **argv)
{
    struct stat st;

    if (argc < 3 || (image = open(argv[1], O_RDWR)) < 0 || fstat(image, &st)) {
        fprintf(stderr, "usage: ftpserver image password [--init]\n");
        return 2;
    }
    image_name = argv[1];
    if (getenv("FTPHOME")) {
        share_set_home(getenv("FTPHOME"));
        h6_write_set_home(getenv("FTPHOME"));
        h6_store_set_home(getenv("FTPHOME"));
    }
    sectors = (uint32_t)(st.st_size / 512);

    if (argc > 3 && !strcmp(argv[3], "--init")) {
        static const char *const folders[] = { "/trapdoor", "/trapdoor/boot", "/trapdoor/apps", "/trapdoor/apps/BareMetal",
                                               "baremetal", "baremetal/bin", "baremetal/floppies", "baremetal/shared",
                                               "baremetal/harddrives", "/THEA1200", "/Amiga" };
        const h6_store_t *store = h6_store(raw, 0, 0);
        for (unsigned i = 0; i < sizeof folders / sizeof *folders; i++) {
            int r = store->make_dir(folders[i]);
            if (r && !(i == 4 && r == H6_STORE_EXISTS))
                return 1;
        }
        char err[80] = "";
        if (h6_write_file(raw, "/trapdoor/boot/boot.txt", "not to change\n", 14, err, sizeof err) ||
            h6_write_file(raw, "/THEA1200/kick.rom", "not to change\n", 14, err, sizeof err)) {
            fprintf(stderr, "%s\n", err);
            return 1;
        }
        return 0;
    }

    if (getenv("FTPPORT"))
        port_21 = atoi(getenv("FTPPORT"));
    if (getenv("FTPCUT"))
        written_limit = (uint32_t)strtoul(getenv("FTPCUT"), 0, 10);
    signal(SIGUSR1, later);
    signal(SIGTERM, stop);
    signal(SIGPIPE, SIG_IGN);

    for (const char *p = "serial log line one\r\nline two\r\n"; *p; p++)
        h6_log_put(*p);
    h6_perf_add(H6_PERF_USB, 25);

    char text[200];
    int n = snprintf(text, sizeof text, "# settings\r\nftp = on\r\npassword= %s \r\n", argv[2]);
    if (!h6_ftp_start(raw, text, (uint32_t)n)) {
        puts("OFF");
        return 0;
    }
    puts("ON");
    fflush(stdout);
    while (!stopping) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        h6_store_hold(0);               /* as h6_menu_poll() does with no job of its own */
        h6_ftp_poll((uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000) + (uint32_t)skipped * 400000u);
        usleep(100);
    }
    return 0;
}
