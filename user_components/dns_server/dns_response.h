#ifndef DNS_RESPONSE_H
#define DNS_RESPONSE_H

#include <stddef.h>
#include <stdint.h>

/* Returns zero for unsupported or malformed input, or insufficient output space.
 * Input and output buffers must be distinct. ip_address is in network order. */
size_t dns_build_response(const uint8_t *query, size_t length, uint32_t ip_address,
                          uint8_t *response, size_t capacity);

#endif
