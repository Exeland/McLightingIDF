/*
 * @FilePath: dns_response.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "dns_response.h"
#include "dns_server.h"

#include <string.h>

enum
{
    DNS_HEADER_SIZE = 12,
    DNS_QUESTION_TAIL_SIZE = 4,
    DNS_A_RECORD_SIZE = 16,
};

_Static_assert(DNS_ANSWER_MAX_SIZE == DNS_QUERY_MAX_SIZE + DNS_A_RECORD_SIZE,
               "The response buffer must fit the largest question and one A record");

size_t dns_build_response(const uint8_t *query, size_t length, uint32_t ip_address,
                          uint8_t *response, size_t capacity)
{
    if (length < DNS_HEADER_SIZE + 1 + DNS_QUESTION_TAIL_SIZE ||
        length > DNS_QUERY_MAX_SIZE || capacity < length + DNS_A_RECORD_SIZE)
        return 0;

    /* Standard query with one question and no other sections. Allow RD, AD and CD. */
    if ((query[2] & 0xfe) || (query[3] & 0xcf) || query[4] != 0 || query[5] != 1 ||
        query[6] || query[7] || query[8] || query[9] || query[10] || query[11])
        return 0;

    const size_t question_tail = length - DNS_QUESTION_TAIL_SIZE;
    size_t cursor = DNS_HEADER_SIZE;
    while (cursor < question_tail)
    {
        size_t label_size = query[cursor++];
        if (label_size == 0)
        {
            if (cursor != question_tail)
                return 0;
            static const uint8_t a_in[] = {0, 1, 0, 1};
            if (memcmp(query + cursor, a_in, sizeof(a_in)) != 0)
                return 0;

            static const uint8_t answer_prefix[] = {
                0xc0, DNS_HEADER_SIZE, /* pointer to question name */
                0, 1, 0, 1,            /* A, IN */
                0, 0, 0, 0,            /* TTL */
                0, 4                   /* IPv4 payload length */
            };
            memcpy(response, query, length);
            response[2] = 0x84; /* response, authoritative, no recursion */
            response[3] = 0;
            response[7] = 1;
            memcpy(response + length, answer_prefix, sizeof(answer_prefix));
            memcpy(response + length + sizeof(answer_prefix), &ip_address, sizeof(ip_address));
            return length + DNS_A_RECORD_SIZE;
        }
        if (label_size > 63 || label_size > question_tail - cursor)
            return 0;
        cursor += label_size;
    }
    return 0;
}
