/* SPDX-License-Identifier: GPL-2.0-only */
#include "store_h6.h"

typedef int (*teststore_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

const h6_store_t *teststore(teststore_raw_t raw);
