/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The configuration the Amiga is running with: see setup_h6.c
 */
#ifndef SETUP_H6_H
#define SETUP_H6_H

#include "config_h6.h"

/* at power on: the default configuration from the stick, if there is one that can be used */
void h6_setup_boot(void);

/* the configuration in use; with none, the defaults. h6_setup_name() is "" with none */
const h6_config_t *h6_setup(void);
int h6_setup_active(void);
const char *h6_setup_name(void);
/* at power-on: there are configurations but none is the default, so the machine waits for a choice */
int h6_setup_waiting(void);
/* the file of the configuration in use has been renamed */
void h6_setup_renamed(const char *name);
/* what was wrong with the default configuration, "" if nothing was */
const char *h6_setup_error(void);

/* load and check a configuration to take at the next reset: 0, or -1 with why in err */
int h6_setup_choose(const char *name, char *err, uint32_t errlen);
/* likewise settings as they are on the screen, saved or not */
int h6_setup_use(const h6_config_t *config, const char *name, char *err, uint32_t errlen);
/* at a reset: 1 if the chosen configuration is now the one in use */
int h6_setup_take(void);

/* the stick, for share_open() */
int h6_setup_raw(uint32_t lba, uint32_t count, void *data);

#endif
