/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdatomic.h>
#include "jtag_bus.h"

static atomic_flag owned = ATOMIC_FLAG_INIT;
static atomic_bool critical;

bool jtag_bus_acquire(void)
{
    return !atomic_flag_test_and_set(&owned);
}

void jtag_bus_release(void)
{
    atomic_store(&critical, false);
    atomic_flag_clear(&owned);
}

void jtag_bus_set_critical(bool value)
{
    atomic_store(&critical, value);
}

bool jtag_bus_critical(void)
{
    return atomic_load(&critical);
}
