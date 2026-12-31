/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The text of a configuration and of default.txt, to be saved on the USB stick: see config_write_h6.c, and
 * config_h6.h for the files themselves
 */
#ifndef CONFIG_WRITE_H6_H
#define CONFIG_WRITE_H6_H

#include <stdint.h>

#include "config_h6.h"

/*
 * Both put the whole file and a 0 into text, which has room bytes, and give the file's length (without the 0), or -1
 * (text is then "", if room is not 0). -1 is for text that does not fit in room or in H6_CONFIG_FILE_MAX, and for
 * anything that would not read back as given. H6_CONFIG_FILE_MAX + 1 bytes of room are always enough. Neither looks at
 * the stick.
 */

/* NAME.cfg, a line for every key (cpuspeed only when not full, floppyspeed when not 1, sharedreadonly when on): h6_config_parse() reads it back as the same configuration */
int h6_config_format(const h6_config_t *config, char *text, uint32_t room);

/*
 * default.txt, for a name in Latin-1 as h6_config_list() gives it; the file is UTF-8. It does not ask whether there is
 * such a configuration, nor whether a FAT file can have that name
 */
int h6_config_format_default(const char *name, char *text, uint32_t room);

/* whether two configurations hold the same settings */
int h6_config_same(const h6_config_t *a, const h6_config_t *b);

#endif
