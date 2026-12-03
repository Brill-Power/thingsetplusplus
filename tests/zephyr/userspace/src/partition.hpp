/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef USERSPACE_TEST_PARTITION_HPP
#define USERSPACE_TEST_PARTITION_HPP

#include <zephyr/kernel.h>

/// @brief Adds the partition with the globals to the memory domain. To be called in
/// supervisor mode by the setup of every suite.
void addThingSetPartition();

/// @brief Grants a thread the EEPROM, which the request handlers use. To be called in
/// supervisor mode for every thread that may start a thread of ThingSet++, which
/// inherits it.
void grantHandlerAccess(k_tid_t thread);

#endif // USERSPACE_TEST_PARTITION_HPP
