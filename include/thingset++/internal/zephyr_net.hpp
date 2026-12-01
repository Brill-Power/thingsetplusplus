/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

/* Zephyr declares functions that share their name with a struct (fs_statvfs, which
 * socket.h pulls in, and net_if_mcast_monitor in net_if.h). That is fine in C, but in
 * C++ the function hides the struct's constructor, which -Wshadow reports. The headers
 * are not ours to change, so the check is off for just these includes. Include this
 * file, rather than the Zephyr headers directly, wherever they are needed. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#pragma GCC diagnostic pop
