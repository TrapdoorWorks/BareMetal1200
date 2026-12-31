/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The network API of BareMetal1200: one connection at a time, with no socket calls and no knowledge of the machine but
 * through api_machine_t. See api.c
 *
 * The caller (h6/api_h6.c), each turn of the machine's loop:
 *
 *     no connection:   on accept, api_open()
 *     a connection:    what has arrived -> api_receive()
 *                      api_step()
 *                      n = api_pull(&p); send some of p; api_sent(how many)
 *                      if api_done(), or the other end has gone: close the socket, api_close()
 *
 * Call api_step() each turn also with no connection: a reboot is done from there, once its answer is away.
 *
 * api_step() makes at most one slow call into the machine: a folder listing, a save, a 32 KB piece of a disk image.
 * Other clients wait their turn; one too many is told API_BUSY_ANSWER and closed.
 */
#ifndef API_H
#define API_H

#include <stdint.h>

#include "http.h"

#define API_PORT            80
#define API_PASSWORD_LEAST  8
#define API_NAME_MAX        100         /* bytes of a configuration's or a floppy's name (H6_CONFIG_NAME_MAX) */
#define API_FILE_MAX        (API_NAME_MAX + 18)     /* with "/Amiga/harddrives/" or "/Amiga/floppies/" before it */
#define API_PATH_MAX        255         /* of a path below baremetal/ */
#define API_TEXT_MAX        4096        /* of a .cfg file */
#define API_ERR_MAX         200
#define API_IMAGE_MAX       1802240u    /* the room a disk image can need */
#define API_PIECE           32768u      /* of it read in one step */
#define API_MEM_MAX         65536u      /* of one readmem */
#define API_MEM_PIECE       4096u
#define API_SCREEN_W        1280u       /* of the picture on the TV */
#define API_SCREEN_H        720u
#define API_LOG_PIECE       4096u
#define API_NAMES_ROOM      32768u
#define API_OUT_ROOM        98304u
#define API_REQUEST_MS      5000u       /* to send the request */
#define API_STALL_MS        15000u      /* an answer nobody takes */
#define API_REBOOT_MS       500u        /* from the answer's last byte handed over to the reboot, for it to leave */

#define API_BUSY_ANSWER     "HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/json\r\n" \
                            "Content-Length: 40\r\nConnection: close\r\n\r\n{\"errors\":[\"busy with another request\"]}"

/* what a machine function answers. err then gets a line for the client, in Latin-1 */
#define API_OK          0
#define API_BAD         (-1)            /* 400: what was given will not do */
#define API_NOT_FOUND   (-2)            /* 404 */
#define API_CONFLICT    (-3)            /* 409: not possible now */

typedef struct {
    const char *version;
    char config[API_NAME_MAX + 1];      /* the configuration in use, "" with none */
    int stopped;                        /* 1: the settings screen holds the Amiga */
} api_info_t;

typedef struct {
    char image[API_PATH_MAX + 1];       /* below baremetal/, Latin-1, "" for none */
    int writable;
    int busy;                           /* something is not on the stick yet, or the motor turns */
} api_drive_t;

typedef struct {
    char image[API_PATH_MAX + 1];       /* below baremetal/, Latin-1 */
    const char *checkpoint;             /* "none", "active", "merging" or "unusable" */
    uint32_t percent, size_mb;          /* of the checkpoint file */
    int warning;                        /* it is nearly full */
    int busy;                           /* a checkpoint is being taken or merged */
    uint32_t progress;                  /* of that, 0..100 */
    char error[API_ERR_MAX];            /* why it cannot be used, or why the last action failed */
} api_hd_t;

/* what checkpoint() is asked for */
enum { API_CP_TAKE, API_CP_REVERT, API_CP_MERGE };

/* what list() is asked for */
enum {
    API_LIST_CONFIGS,                   /* names without ".cfg", as h6_config_list() */
    API_LIST_FLOPPIES,                  /* file names of the .adf files directly in baremetal/floppies, and the whole
                                           paths of those directly in /Amiga/floppies */
    API_LIST_ROMS,                      /* paths below baremetal/, as a configuration has them: "roms/kick31.rom",
                                           or from the top of the stick, "/THEA1200/Kickstarts/kick31.rom" */
    API_LIST_HARDFILES,                 /* likewise "harddrives/system.vhd" */
    API_LIST_SHARED,                    /* likewise folders: "shared", "shared/games" */
    API_LIST_CDROMS                     /* likewise CD images: "cdroms/disc.iso" */
};

/* what the settings screen's Machine tab has. The passphrase, password and key are never given out */
typedef struct {
    int zone;                           /* minutes east of UTC */
    char host[64], ssid[64];
    int passphrase_set, api, ftp, password_set, key_set;
} api_settings_info_t;

/*
 * The machine. ctx is the pointer given to api_init(). All names, paths and messages are Latin-1, 0 ended; the text of
 * a .cfg file is as on the stick (UTF-8). Every function is called from api_step() only, and must not block for longer
 * than the settings screen's own work does. err has API_ERR_MAX bytes and is "" on entry.
 *
 * Before any function that changes something, api.c has asked busy() and found 0.
 */
typedef struct {
    void (*info)(void *ctx, api_info_t *out);
    /* 1 while the settings screen has an unsaved edit, a question or a file job open: changes are then refused */
    int (*busy)(void *ctx);

    /* reset the Amiga as the keyboard does (h6_reset_request()). Neither this nor start may close the API's sockets */
    int (*reset)(void *ctx, char *err);
    /* restart the whole A1200, back into BareMetal1200 (h6_reboot_request()). What the Amiga has written and is not on
     * the stick yet is this function's to save. It is called once, after the answer has been sent */
    void (*reboot)(void *ctx);
    /* on 0: stop the Amiga on the settings screen; on 1: start it from cold. Already so is API_OK */
    int (*power)(void *ctx, int on, char *err);

    int (*drive_count)(void *ctx);                      /* the floppy drives there are, 0 to 4 */
    void (*drive_info)(void *ctx, int drive, api_drive_t *out);
    /* save what the Amiga wrote, so that the disk may be changed (h6_floppy_ready()): API_OK, or API_CONFLICT */
    int (*drive_ready)(void *ctx, int drive, char *err);
    /* find baremetal/floppies/name, or a name that is a path in /Amiga/floppies, and remember it for image_read() and drive_insert(): API_OK and its size */
    int (*image_open)(void *ctx, const char *name, uint32_t *size, char *err);
    /* length bytes of it from offset, all of them: 0, or -1 */
    int (*image_read)(void *ctx, uint32_t offset, void *to, uint32_t length);
    /* the opened file, read whole into data, goes into a ready drive (h6_disk_change(), not at once) */
    int (*drive_insert)(void *ctx, int drive, const void *data, uint32_t size, char *err);
    /* empty the drive. Without discard, drive_ready() has just succeeded. With discard, what cannot be saved is thrown
     * away (h6_disk_eject() again if it refuses) */
    int (*drive_eject)(void *ctx, int drive, int discard, char *err);

    /* 1 and the path of the image in CD0: (API_PATH_MAX + 1 bytes, as API_LIST_CDROMS has them; "" for none), or 0 if
     * there is no CD drive. And another image into the running Amiga's drive, or with "" none */
    int (*cd_info)(void *ctx, char *image);
    int (*cd_change)(void *ctx, const char *path, char *err);

    /* API_LIST_*: the names one after another in to, each ended by a 0, sorted: how many (only whole names that fit in
     * room), or API_*. A folder that is not there is 0 */
    int (*list)(void *ctx, int what, char *to, uint32_t room, char *err);

    /* 1 and the name in default.txt (API_NAME_MAX + 1 bytes), or 0 */
    int (*config_default)(void *ctx, char *name);
    /* the text of NAME.cfg, at most room bytes: its length, or API_* */
    int (*config_read)(void *ctx, const char *name, char *text, uint32_t room, char *err);
    /* create or replace NAME.cfg with text, after h6_config_parse() and h6_config_validate(c, 0): API_BAD with why if
     * they refuse. text[length] is 0 */
    int (*config_write)(void *ctx, const char *name, const char *text, uint32_t length, char *err);
    /* a default.txt that names it goes first */
    int (*config_delete)(void *ctx, const char *name, char *err);
    /* API_CONFLICT if `to` is taken; default.txt and the running configuration's name follow */
    int (*config_rename)(void *ctx, const char *name, const char *to, char *err);
    /* as Start on the settings screen: load, check, reset, and start a stopped Amiga */
    int (*config_start)(void *ctx, const char *name, char *err);
    /* name it in default.txt, or with name 0 delete default.txt */
    int (*config_set_default)(void *ctx, const char *name, char *err);

    /* hard drive 0 or 1: 1 and out, or 0 with no such drive */
    int (*hd_info)(void *ctx, int unit, api_hd_t *out);
    /* take (size_mb, 0 the usual), revert or merge the drive's checkpoint. API_CONFLICT unless the Amiga is off. Take
     * and merge may go on after this returns: hd_info() tells */
    int (*checkpoint)(void *ctx, int unit, int action, uint32_t size_mb, char *err);

    /* developer=on only */
    /* the serial log from position `from`: up to room bytes into to, how many; *first is the position of the first of
     * them (later than `from` if that has been overwritten; with none, where the next byte will be) */
    uint32_t (*log_read)(void *ctx, uint32_t from, char *to, uint32_t room, uint32_t *first);
    /* lines of text about speed, uptime, network and USB, 0 ended, at most room bytes with the 0 */
    void (*status)(void *ctx, char *to, uint32_t room);
    /* 1 if all of address to address + length - 1 is chip or fast memory. length is 1 to API_MEM_MAX */
    int (*mem_check)(void *ctx, uint32_t address, uint32_t length);
    /* copy a piece of a range that passed: 0, or -1 */
    int (*mem_read)(void *ctx, uint32_t address, void *to, uint32_t length);

    void (*settings_get)(void *ctx, api_settings_info_t *out);
    /* name: timezone, hostname, ssid, passphrase, api, ftp or password; value is printable ASCII, maybe empty */
    int (*settings_set)(void *ctx, const char *name, const char *value, char *err);
    /* leave for trapdoor's menu (a restart), as carefully as reboot */
    int (*linux_restart)(void *ctx, char *err);
    /* open or close the menu on the A1200's screen (h6_menu_toggle()) */
    int (*menu)(void *ctx, char *err);
    /* a floppy's image, or with hard a drive file: what is "new", "copy", "rename", "delete" or "tovhd"; to is the other name of
     * a copy or rename, else ""; mb the size of a new drive file */
    int (*disk_file)(void *ctx, int hard, const char *what, const char *name, const char *to, uint32_t mb, char *err);
    /* 1 while a drive file is being written, with percent; message (API_ERR_MAX) says how the last one ended */
    int (*file_job)(void *ctx, int *percent, char *message);
    /* line y of the picture on the TV, API_SCREEN_W pixels as blue, green, red: 0, or -1 with no picture */
    int (*screen_row)(void *ctx, uint32_t y, uint8_t *to);
} api_machine_t;

/* the network settings (access_h6.h) */
typedef struct {
    h6_password_t password;             /* as a salted hash: access_h6.h */
    uint16_t port;
    uint8_t developer;
    uint8_t memory_write;               /* read and kept; this version has no writemem */
} api_settings_t;

/* 1 if the API is to listen. With no password of 8 to 64 bytes every call is answered 401 */
int api_settings_parse(api_settings_t *settings, const void *text, uint32_t size);

typedef struct {
    const api_machine_t *machine;
    void *ctx;
    api_settings_t settings;
    uint8_t *image;
    uint32_t image_room;
    http_gate_t gate;                   /* stays from one connection to the next */

    int state;
    uint32_t started, progress, received;
    http_t http;

    char head[512];
    uint32_t head_length, head_sent;
    const uint8_t *data;                /* the piece of the body being sent */
    uint32_t data_length, data_sent;
    uint32_t mem_next, mem_left;        /* what readmem, or with screen the screenshot, has still to fetch */
    uint8_t screen;                     /* mem_next is then a line of the picture */

    int drive;                          /* a mount under way */
    uint32_t size, offset;
    char before[API_PATH_MAX + 1];

    uint32_t reboot_at;                 /* a reboot asked for: stays from one connection to the next */
    uint8_t reboot, reboot_timed;

    char names[API_NAMES_ROOM];
    char out[API_OUT_ROOM];
    char text[API_TEXT_MAX + 1];
} api_t;

/* once, on an api_t of any content. image: image_room bytes for a disk image, API_IMAGE_MAX for any there is */
void api_init(api_t *a, const api_machine_t *machine, void *ctx, const api_settings_t *settings, uint8_t *image,
              uint32_t image_room);
void api_open(api_t *a, uint32_t now_ms);
/* bytes from the client, any number; they are all taken */
void api_receive(api_t *a, const void *data, uint32_t length);
void api_step(api_t *a, uint32_t now_ms);
/* what there is to send now: the length, and *data. 0 while there is nothing yet */
uint32_t api_pull(const api_t *a, const uint8_t **data);
void api_sent(api_t *a, uint32_t length, uint32_t now_ms);
/* 1: close the connection (all is sent, or it is given up) */
int api_done(const api_t *a);
/* the connection is closed; a mount under way is dropped and the drive left as it was */
void api_close(api_t *a);

#endif
