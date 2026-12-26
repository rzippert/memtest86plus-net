// SPDX-License-Identifier: GPL-2.0
#ifndef NET_H
#define NET_H
/**
 * \file
 *
 * Provides a minimal, polled, UDP broadcast datagram service over a small set
 * of Intel Ethernet controllers. There is deliberately no ARP, DHCP or TCP:
 * datagrams are sent from 0.0.0.0 to 255.255.255.255, so that no network
 * configuration is needed and no state has to be kept.
 *
 *//*
 * Copyright (C) 2026 Renato Zippert.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * The largest payload net_send() will transmit, in bytes.
 */
#define NET_MAX_PAYLOAD     400

/**
 * The UDP port used for both directions unless another one is configured.
 */
#define NET_DEFAULT_PORT    6686

/**
 * Finds the first supported Ethernet controller, preferring one that has link,
 * reserves pinned memory for its DMA rings and buffers, and starts it.
 * Must be called while the memory map can still be altered.
 *
 * \returns true if a controller was started.
 */
bool net_init(uint16_t port);

/**
 * Returns true if net_init() succeeded and the controller is still in use.
 */
bool net_is_up(void);

/**
 * Returns true if the controller currently reports link.
 */
bool net_has_link(void);

/**
 * Returns the MAC address of the controller as 12 hexadecimal digits.
 */
const char *net_mac_string(void);

/**
 * Broadcasts one datagram. Never blocks for more than about a millisecond: the
 * datagram is dropped if the transmit ring stays full.
 */
void net_send(const char *payload, size_t length);

/**
 * Fetches the payload of the next datagram received on the configured port, if
 * there is one. The payload is truncated to size - 1 bytes and NUL terminated.
 *
 * \returns the number of bytes stored, 0 if nothing is waiting.
 */
size_t net_receive(char *buffer, size_t size);

/**
 * Waits (for a bounded time) until all queued datagrams have been sent.
 */
void net_flush(void);

#endif // NET_H
