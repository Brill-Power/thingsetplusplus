/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

/* Zephyr declares functions that share a name with a struct (fs_statvfs,
 * net_if_mcast_monitor), which -Wshadow reports in C++. Include this file instead of
 * the Zephyr headers. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#pragma GCC diagnostic pop
