/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * FTP to the USB stick: see ftp_h6.c
 */
#ifndef FTP_H6_H
#define FTP_H6_H

#include <stdint.h>

#include "write_h6.h"

/*
 * text: the network settings as read (length bytes), and the server is on only if it has "ftp=on" and a "password=" of 8
 * to 64 characters. raw: the stick, read and written; it is kept. Once, after h6_dosdir_store(h6_store(...)) if that
 * is called at all. 1 if the server is on
 */
int h6_ftp_start(write_raw_t raw, const char *text, uint32_t length);
/* each turn of the machine's loop, with the chips' lock held, after h6_menu_poll(). now_ms only goes up, may wrap */
void h6_ftp_poll(uint32_t now_ms);
/* 1 while a file is being received: the stick is being written */
int h6_ftp_uploading(void);

/* ---- for start_h6.c to define --------------------------------------------------------------------------------- */

/*
 * Is the machine using this file, or one in this folder: an attached hard drive, a disk in a floppy drive? Its sectors
 * must then not be freed or written. path: UTF-8, '/' between the parts, in the stick's own names, as a configuration
 * writes it: below baremetal/ ("floppies/Game.adf"), or from the top of the stick ("/Amiga/floppies/Game.adf"); each file
 * has one name (share_canonical). Compare ignoring case
 */
int h6_ftp_in_use(const char *path);
/* 1 while the settings screen has a question or a file job open, and nothing should be changed under it */
int h6_ftp_screen_busy(void);
/* SITE REBOOT, the answer sent: restart once the stick is at rest (h6_reboot_request) */
void h6_ftp_reboot(void);

#endif
