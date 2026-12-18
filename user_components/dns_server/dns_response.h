/*
 * @FilePath: dns_response.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef DNS_RESPONSE_H
#define DNS_RESPONSE_H

#include <stddef.h>
#include <stdint.h>

/* Returns zero for unsupported or malformed input, or insufficient output space.
 * Input and output buffers must be distinct. ip_address is in network order. */
size_t dns_build_response(const uint8_t *query, size_t length, uint32_t ip_address,
                          uint8_t *response, size_t capacity);

#endif
