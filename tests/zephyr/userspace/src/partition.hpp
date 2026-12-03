/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef USERSPACE_TEST_PARTITION_HPP
#define USERSPACE_TEST_PARTITION_HPP

/// @brief Lets the user-mode test threads reach the globals of ThingSet++ and of the
/// tests. To be called in supervisor mode, by every suite's setup function.
void addThingSetPartition();

#endif // USERSPACE_TEST_PARTITION_HPP
