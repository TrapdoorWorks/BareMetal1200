/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Writes to the stick that wait their turn: see queue_h6.c
 */
#ifndef QUEUE_H6_H
#define QUEUE_H6_H

#include <stdint.h>

/* how a write and a flush are really done: 0, or -1 */
void h6_queue_init(int (*write)(uint32_t lba, uint32_t count, void *data), int (*flush)(void));
/* while held, the stick driver queues writes and flushes and does not do them */
void h6_queue_hold(int hold);
int h6_queue_held(void);
/* put a write, or a flush, at the end: 0, or -1 if there is no room */
int h6_queue_add(uint32_t lba, uint32_t count, const void *data);
int h6_queue_add_flush(void);
/* count sectors just read from the stick at lba: make them what they will be when all that waits is done */
void h6_queue_over(uint32_t lba, uint32_t count, void *data);
/* do the oldest. 0, or -1: it failed, and all behind it is dropped, as if the power had gone at that moment */
int h6_queue_step(void);
int h6_queue_drain(void);
int h6_queue_pending(void);             /* how many wait */
void h6_queue_discard(void);            /* another stick */
/* how often waiting writes have been lost, and how often one has been done: to notice either */
uint32_t h6_queue_losses(void);
uint32_t h6_queue_moves(void);

#endif
