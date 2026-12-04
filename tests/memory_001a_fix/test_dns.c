#include "dns_response.h"
#include "dns_server.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const uint8_t *input, size_t length, size_t capacity, int accept)
{
    static const uint8_t ip[] = {192, 168, 4, 1};
    uint32_t address;
    memcpy(&address, ip, sizeof(ip));
    uint8_t *query = malloc(length ? length : 1);
    uint8_t *guarded = malloc(capacity + 2);
    assert(query && guarded);
    memcpy(query, input, length);
    memset(guarded, 0xa5, capacity + 2);

    uint8_t *response = guarded + 1;
    size_t result = dns_build_response(query, length, address, response, capacity);
    assert(guarded[0] == 0xa5 && guarded[capacity + 1] == 0xa5);
    assert(memcmp(query, input, length) == 0);
    if (accept) {
        const uint8_t answer[] = {
            0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, 192, 168, 4, 1
        };
        assert(result == length + sizeof(answer));
        assert(response[0] == query[0] && response[1] == query[1]);
        assert(response[2] == 0x84 && response[3] == 0 && response[7] == 1);
        assert(memcmp(response + 12, query + 12, length - 12) == 0);
        assert(memcmp(response + length, answer, sizeof(answer)) == 0);
    } else {
        assert(result == 0);
    }
    for (size_t i = result; i < capacity; ++i)
        assert(response[i] == 0xa5);
    free(guarded);
    free(query);
}

int main(void)
{
    uint8_t query[DNS_QUERY_MAX_SIZE + 1] = {
        0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 'a', 0, 0, 1, 0, 1
    };
    check(query, 19, 35, 1);
    for (size_t i = 0; i < 19; ++i)
        check(query, i, 96, 0);
    check(query, 19, 34, 0);
    query[12] = 64;
    check(query, 19, 96, 0);
    query[12] = 0xc0;
    check(query, 19, 96, 0);
    query[12] = 6;
    check(query, 19, 96, 0);
    query[12] = 1;
    query[14] = 1;
    check(query, 19, 96, 0);
    query[14] = 0;
    query[16] = 28;
    check(query, 19, 96, 0);
    query[16] = 1;
    query[11] = 1;
    check(query, 19, 96, 0);
    query[11] = 0;
    check(query, 19, 35, 1);

    static const uint8_t multi_label[] = {
        0x12, 0x34, 1, 0x30, 0, 1, 0, 0, 0, 0, 0, 0,
        1, 'a', 2, 'b', 'c', 0, 0, 1, 0, 1
    };
    check(multi_label, sizeof(multi_label), sizeof(multi_label) + 16, 1);

    const uint8_t question_end[] = {0, 0, 1, 0, 1};
    for (size_t length = 79; length <= 80; ++length) {
        query[12] = (uint8_t)(length - 13 - sizeof(question_end));
        memset(query + 13, 'a', query[12]);
        memcpy(query + length - sizeof(question_end), question_end, sizeof(question_end));
        check(query, length, length + 16, 1);
    }
    check(query, sizeof(query), 97, 0);
    check(query, 80, 95, 0);
    check(query, 80, 96, 1);
    puts("MEM-01: DNS bounds and recovery PASS");
}
