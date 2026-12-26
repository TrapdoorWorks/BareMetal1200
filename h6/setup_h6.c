/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Which configuration (config_h6.c) the Amiga runs with. At power on it is the one baremetal/configs/default.txt names;
 * the popup can choose another, which is taken at the Amiga's next reset. With no configuration, or with one that
 * cannot be used, the machine starts as it did before there were any: from the ROM file, drive.vhd and df0.adf.
 */

#include <stdint.h>

#include "setup_h6.h"
#include "share_h6.h"
#include "usb_h6.h"
#include "support.h"

static h6_config_t current, next;
static char name[H6_CONFIG_NAME_MAX + 1], next_name[H6_CONFIG_NAME_MAX + 1];
static char error[H6_CONFIG_ERR_MAX];
static int active, chosen, waiting;

int h6_setup_raw(uint32_t lba, uint32_t count, void *data)
{
    return usb_h6_disk(lba, count, data, 0);
}

static void copy_name(char *to, const char *from)
{
    int i = 0;
    for (; from[i] && i < H6_CONFIG_NAME_MAX; i++)
        to[i] = from[i];
    to[i] = 0;
}

int h6_setup_choose(const char *which, char *err, uint32_t errlen)
{
    chosen = 0;
    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw))
        return -1;
    if (h6_config_load(which, &next, err, errlen) || h6_config_validate(&next, 1, err, errlen))
        return -1;
    copy_name(next_name, which);
    chosen = 1;
    return 0;
}

int h6_setup_use(const h6_config_t *config, const char *which, char *err, uint32_t errlen)
{
    chosen = 0;
    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw) || h6_config_validate(config, 1, err, errlen))
        return -1;
    next = *config;
    copy_name(next_name, which);
    chosen = 1;
    return 0;
}

int h6_setup_take(void)
{
    if (!chosen)
        return 0;
    chosen = 0;
    current = next;
    copy_name(name, next_name);
    active = 1;
    error[0] = 0;
    kprintf("[H6] configuration %s\n", name);
    return 1;
}

void h6_setup_boot(void)
{
    char which[H6_CONFIG_NAME_MAX + 1];

    h6_config_defaults(&current);
    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw))
        return;
    int r = h6_config_default(which, error, sizeof error);
    if (r == 1 && !h6_setup_choose(which, error, sizeof error))
        h6_setup_take();
    /* no default, or no configuration at all: wait to be told. Not where none could be saved. */
    share_entry_t folder;
    if (!r)
        waiting = share_lookup(0, "baremetal/configs", &folder) == 1 && folder.directory;
    if (error[0])
        kprintf("[H6] configuration: %s\n", error);
}

int h6_setup_waiting(void)
{
    return waiting;
}

const h6_config_t *h6_setup(void)
{
    return &current;
}

int h6_setup_active(void)
{
    return active;
}

void h6_setup_renamed(const char *to)
{
    copy_name(name, to);
}

const char *h6_setup_name(void)
{
    return name;
}

const char *h6_setup_error(void)
{
    return error;
}
