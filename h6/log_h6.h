/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What goes to the serial port, kept in memory as well, so that it can be read over the network: see log_h6.c
 */
#ifndef LOG_H6_H
#define LOG_H6_H

#include <stdint.h>

#define H6_LOG_SIZE     0x10000u        /* the last 64 KB */

/* one character. From either core */
void h6_log_put(char c);

/*
 * Up to max bytes from position "from" (a count of all characters since the start, which may wrap) into out. *first gets
 * the position of the first byte given: later than "from" if that has been overwritten. Returns how many
 */
uint32_t h6_log_read(uint32_t from, char *out, uint32_t max, uint32_t *first);

#endif
