/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Named Amiga configurations from the USB stick: see config_h6.c
 *
 *   baremetal/configs/NAME.cfg      one configuration, lines of key=value
 *   baremetal/configs/default.txt   config=NAME
 */
#ifndef CONFIG_H6_H
#define CONFIG_H6_H

#include <stdint.h>

#include "share_h6.h"

#define H6_CONFIG_PATH_MAX  255         /* bytes of a path as written in the file */
#define H6_CONFIG_NAME_MAX  100         /* of a configuration's name, without ".cfg" */
#define H6_CONFIG_FILE_MAX  4096        /* of a .cfg file or default.txt */
#define H6_CONFIG_ERR_MAX   160         /* room that holds any error message but the longest paths, which are cut */

enum { H6_PORT_NONE, H6_PORT_MOUSE, H6_PORT_JOYSTICK };
enum { H6_CPU_FULL, H6_CPU_A1200, H6_CPU_A500 };

typedef struct {
    /* paths below baremetal/, UTF-8 as written; "" is none. Look them up with h6_config_file() */
    char kickstart[H6_CONFIG_PATH_MAX + 1];
    char extrom[H6_CONFIG_PATH_MAX + 1];    /* an extended ROM; a 1 MB Kickstart file has its own */
    char harddrive[H6_CONFIG_PATH_MAX + 1];
    char harddrive1[H6_CONFIG_PATH_MAX + 1];  /* Device 1; harddrive is Device 0 */
    char df0[H6_CONFIG_PATH_MAX + 1];
    char df1[H6_CONFIG_PATH_MAX + 1];
    char df2[H6_CONFIG_PATH_MAX + 1];
    char df3[H6_CONFIG_PATH_MAX + 1];
    uint8_t ntsc;                        /* video=ntsc: 1; pal (the default): 0 */
    uint8_t floppydrives;                /* how many the machine has: 1 to 4, by default 2 */
    char shared[H6_CONFIG_PATH_MAX + 1];  /* a folder: the volume Shared: */
    char cd[H6_CONFIG_PATH_MAX + 1];    /* a CD image (.iso): the disc in CD0:; with none there is no drive */
    uint8_t sharedreadonly;             /* 1: the Amiga cannot change what is in it; 0 (the default): it can */
    int8_t sharedboot;                  /* Shared: boot priority, -127 to 127; -128 (the default) cannot be booted */
    uint8_t graphicscard;               /* 1 on (the default), 0 off */
    uint16_t chipmem;                   /* KB: 512, 1024 or 2048 (the default) */
    uint8_t fastmem;                    /* MB: 8 (the default) or 0 */
    uint8_t z3mem;                      /* more fast memory, MB: 0 (the default), or 1, 2, 4 ... 128 */
    uint8_t rtgmem;                     /* the graphics card's, MB: 4, 8 (the default) or 16 */
    uint8_t floppyclick, hardsound;     /* drive sounds, 0 (off) to 100: the floppy head's clicks, the disk's ticks */
    uint8_t stereo;                     /* separation, 0 (mono) to 100 (the default: as the Amiga has it) */
    uint8_t port0, port1;               /* H6_PORT_*: by default a mouse and a joystick */
    uint8_t cpuspeed;                   /* H6_CPU_*: as fast as it goes (the default), or about a stock machine */
    uint8_t floppyspeed;                /* floppies read at 1 (the default), 2, 4 or 8 times a real drive's speed */
    uint8_t network;                    /* bsdsocket.library offered to the Amiga: 1 on (the default), 0 off */
} h6_config_t;

/* the values of a file that says nothing */
void h6_config_defaults(h6_config_t *config);

/*
 * Everywhere below: err gets a line for the screen (Latin-1), at most errlen bytes with its 0; "" on success.
 * Except for h6_config_parse(), share_open() must have found the stick's volume first.
 */

/* the text of a .cfg file: 0, or -1 (config is then partly filled). Does not look at the stick */
int h6_config_parse(h6_config_t *config, const void *text, uint32_t size, char *err, uint32_t errlen);

/* is there a Kickstart, and is every file named there and of a kind we can use? 0, or -1 with the first fault */
int h6_config_validate(const h6_config_t *config, int to_run, char *err, uint32_t errlen);

/* the first 8 bytes of a ROM: can the machine start from it? An extended ROM, as AROS's, cannot, whatever it looks like */
int h6_config_kick(const uint8_t *head);

/*
 * where the Kickstart is in a file of 256 KB, 512 KB or 1 MB, which is an extended ROM and a Kickstart in either order:
 * 0 or 0x80000, or -1 when there is none or it cannot be read
 */
int32_t h6_config_kick_at(const share_entry_t *file);

/* a path from a configuration: 1 found, 0 not there (or not Latin-1), -1 trouble */
int h6_config_file(const char *path, share_entry_t *out);

/*
 * The names in baremetal/configs, without ".cfg", Latin-1, sorted ignoring case: how many are in names (the first max
 * of them, if there are more), or -1. No folder is no configurations
 */
int h6_config_list(char names[][H6_CONFIG_NAME_MAX + 1], int max, char *err, uint32_t errlen);

/* read and parse baremetal/configs/NAME.cfg (name as h6_config_list() gives it): 0, or -1. Does not validate */
int h6_config_load(const char *name, h6_config_t *config, char *err, uint32_t errlen);

/* what default.txt names: 1 and name, 0 if there is no default.txt, -1 if it cannot be used */
int h6_config_default(char name[H6_CONFIG_NAME_MAX + 1], char *err, uint32_t errlen);

#endif
