/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A small FTP server: one client at a time, passive mode only. It touches no socket and no disk itself: the two
 * tables of calls below do that, so it also builds on a PC (ftptest/). See ftp.c
 */
#ifndef FTP_H
#define FTP_H

#include <stdint.h>

#include "../access_h6.h"

#define FTP_AGAIN       (-35)       /* accept, recv, send: nothing now (NS_EWOULDBLOCK) */
#define FTP_PATH_MOST   240         /* bytes of a path, "/" at its start */
#define FTP_NAME_MOST   512         /* bytes of one name, as dir_next gives it */
#define FTP_BUFFER      16384       /* most moved in one step */
#define FTP_PASSWORD_MOST 64

/* non-blocking stream sockets, after the ns_* calls of net.h. A socket is 0 or more; anything below 0 is a failure */
typedef struct {
    int (*socket)(void);
    int (*bind)(int s, uint16_t port);                      /* any address: 0, or below 0 */
    int (*listen)(int s, int backlog);
    int (*accept)(int s, uint32_t *ip);                     /* a new socket, and who it is */
    int (*recv)(int s, void *data, uint32_t length);        /* 0: the other end has closed */
    int (*send)(int s, const void *data, uint32_t length);  /* bytes taken */
    void (*close)(int s, int reset);                        /* reset: drop it, what is unsent too */
    int (*local_ip)(int s, uint32_t *ip);                   /* our address on a connection */
} ftp_net_t;

typedef struct {
    uint64_t size;
    uint8_t directory, readonly;
    uint16_t year;
    uint8_t month, day, hour, minute, second;
} ftp_info_t;

/*
 * The files. A path is absolute and tidy ("/", "/floppies/A.adf"): no ".", "..", empty part, '\' or control character,
 * in the bytes the client sent. The calls with "why" return 0, or an FTP reply code (450, 451, 452, 550, 553) with a
 * short reason in *why
 */
typedef struct {
    int (*stat)(const char *path, ftp_info_t *info, const char **why);
    /* one listing at a time. next: 1 a name, 0 the end, -1 trouble */
    int (*dir_open)(const char *path, const char **why);
    int (*dir_next)(char name[FTP_NAME_MOST], ftp_info_t *info);
    /* one file read at a time. read: bytes, 0 the end, -1 trouble. close: says if what was read can be trusted */
    int (*read_open)(const char *path, uint64_t *size, const char **why);
    int32_t (*read)(void *data, uint32_t count);
    int (*read_close)(const char **why);
    /*
     * One upload at a time. Nothing is visible before write_end(); it, or write_abort(), ends it. After a failed write
     * or write_end the upload is over: no abort is needed, but one does no harm
     */
    int (*write_open)(const char *path, const char **why);
    int (*write)(const void *data, uint32_t count, const char **why);
    int (*write_end)(const char **why);
    void (*write_abort)(void);
    int (*remove)(const char *path, const char **why);
    int (*make_dir)(const char *path, const char **why);
    int (*remove_dir)(const char *path, const char **why);      /* an empty one */
    int (*rename)(const char *from, const char *to, const char **why);     /* both in the same folder */
    /* SITE REBOOT: may it be now? then, once the answer has gone out, do it. Both 0: not offered */
    int (*reboot_check)(const char **why);
    void (*reboot)(void);
} ftp_fs_t;

/* the server; the caller has one (static: it is some 20 KB) and ftp_start() sets it up. For ftp.c only */
typedef struct {
    const ftp_net_t *net;
    const ftp_fs_t *fs;
    uint16_t port, data_port;
    h6_password_t password;             /* as a salted hash */
    int listener, data_listener, control, data;     /* -1: none */
    uint32_t peer, now, retry, activity, progress, ended, locked_at;
    uint8_t tried, locked, fails, logged, ascii, passive, quitting, rebooting, rename_given, data_end;
    int transfer;
    uint64_t expected, received;                    /* expected: from ALLO, 0 not said */
    char cwd[FTP_PATH_MOST + 1], from[FTP_PATH_MOST + 1], listed[FTP_PATH_MOST + 1];
    char line[1024];
    uint32_t line_length;
    char out[2048];
    uint32_t out_length, out_at;
    uint8_t buffer[FTP_BUFFER] __attribute__((aligned(64)));
    uint32_t length, at;                            /* of buffer: held, and how far it has gone */
} ftp_t;

/* password: copied. The sockets are opened by ftp_poll(), and closed by ftp_stop() */
void ftp_start(ftp_t *f, const ftp_net_t *net, const ftp_fs_t *fs, const h6_password_t *password, uint16_t port,
               uint16_t data_port);
/* one small step. now_ms only goes up, and may wrap */
void ftp_stop(ftp_t *f);
void ftp_poll(ftp_t *f, uint32_t now_ms);
/* 1 while a file is being received */
int ftp_uploading(const ftp_t *f);

#endif
