/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The network settings, which are trapdoor's too: one file for both (access_h6.h), at the top of the stick
 */
#ifndef NETFILE_H6_H
#define NETFILE_H6_H

#include <stdint.h>

#include "share_h6.h"

#define H6_NET_FILE     "/trapdoor/config/network.txt"
#define H6_AIR_FILE     "/trapdoor/config/wifi.bin"     /* secret_h6.h */
#define H6_NET_ROOM     2048

/*
 * What H6_NET_FILE says, share_open() done: its length, 0 for no settings, or -1 if it is there and cannot be read.
 * Until it is first saved, the files that were ours alone before are read in its place, one after another
 */
static inline int h6_netfile_read(char text[H6_NET_ROOM])
{
    static const char *const before[] = { "baremetal/api.txt", "baremetal/network.txt", "baremetal/time.txt" };
    share_entry_t file;
    int found = share_lookup(0, H6_NET_FILE, &file);
    uint32_t n = 0;

    if (found < 0)
        return -1;
    if (found == 1)
        return file.directory || file.size > H6_NET_ROOM || share_read(&file, 0, text, (uint32_t)file.size) != (int32_t)file.size
               ? -1 : (int)file.size;
    for (int i = 0; i < 3; i++) {
        if (share_lookup(0, before[i], &file) != 1 || file.directory)
            continue;
        if (!i)                         /* a password there meant the web page too, unless the file said otherwise */
            for (const char *p = "api=on\n"; *p; p++)
                text[n++] = *p;
        if (file.size + 1 > H6_NET_ROOM - n || share_read(&file, 0, text + n, (uint32_t)file.size) != (int32_t)file.size)
            return -1;
        if (file.size >= 3 && (uint8_t)text[n] == 0xef && (uint8_t)text[n + 1] == 0xbb && (uint8_t)text[n + 2] == 0xbf)
            text[n] = text[n + 1] = text[n + 2] = ' ';     /* Notepad's mark */
        n += (uint32_t)file.size;
        text[n++] = '\n';
    }
    return (int)n;
}

#endif
