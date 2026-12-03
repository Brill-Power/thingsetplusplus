/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef USERSPACE_TEST_PARTITION_HPP
#define USERSPACE_TEST_PARTITION_HPP

#include <zephyr/kernel.h>

/// @brief Lets the user-mode test threads reach the globals of ThingSet++ and of the
/// tests. To be called in supervisor mode, by every suite's setup function.
void addThingSetPartition();

/// @brief Gives a thread what the request handlers of the tests use: the EEPROM. To be
/// called in supervisor mode for every thread that may be the one to start a thread of
/// ThingSet++, as an application does for its ThingSet thread before it starts it: the
/// threads that ThingSet++ starts have the access of the thread that started them, and
/// it is they that run the handlers.
void grantHandlerAccess(k_tid_t thread);

#endif // USERSPACE_TEST_PARTITION_HPP
