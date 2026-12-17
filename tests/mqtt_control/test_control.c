#include "../../user_components/http_app/direct_atag.h"
#include "mqtt_control.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool parse(const char *text, led_control_t *control)
{
    return mqtt_control_parse(text, strlen(text), control);
}

static void check_atag_vectors(void)
{
    FILE *fixture = fopen("tests/direct_atag/vectors.txt", "r");
    assert(fixture);
    char name[32], hex[1101];
    int mask;
    unsigned count = 0;
    while (fscanf(fixture, "%31s %d %1100s", name, &mask, hex) == 3) {
        uint8_t bytes[550];
        size_t length = strlen(hex) / 2;
        for (size_t i = 0; i < length; ++i) {
            unsigned byte;
            assert(sscanf(hex + 2 * i, "%2x", &byte) == 1);
            bytes[i] = (uint8_t)byte;
        }
        direct_atag_t decoded = {0};
        assert(direct_atag_parse(bytes, length, &decoded) == (mask >= 0));
        if (mask >= 0) {
            assert(decoded.sequence == 0x12345678);
            assert(strcmp(decoded.token, "00112233445566778899aabbccddeeff") == 0);
            const bool speed = mask & DIRECT_SPEED;
            const bool brightness = mask & DIRECT_BRIGHTNESS;
            const bool rgb = mask & DIRECT_RGB;
            assert(decoded.snapshot.fields == ((speed ? LED_CONTROL_SPEED : 0) |
                   (brightness ? LED_CONTROL_BRIGHTNESS : 0) | (rgb ? LED_CONTROL_COLOR : 0)));
            assert(decoded.snapshot.speed == (speed ? 120 : 0) &&
                   decoded.snapshot.brightness == (brightness ? 160 : 0) &&
                   decoded.snapshot.color == (rgb ? 0xff8000 : 0));
            if (strncmp(name, "mask_", 5) == 0 || strcmp(name, "full") == 0)
                assert(length == 24u + 3u * speed + 3u * brightness + 5u * rgb);
        } else {
            assert(decoded.sequence == 0 && decoded.snapshot.fields == 0);
        }
        ++count;
    }
    assert(feof(fixture) && count == 23);
    fclose(fixture);
    puts("ATAG v2 shared vectors PASS");
}

int main(void)
{
    check_atag_vectors();
    led_control_t value;
    assert(parse("{\"state\":\"ON\",\"brightness\":50,\"speed\":100,"
                 "\"color\":{\"r\":255,\"g\":0,\"b\":128},\"effect\":\"STATIC\",\"effect_id\":0}", &value));
    assert(value.fields == 31 && value.on && value.brightness == 128 && value.color == 0xff0080);
    char state[160];
    assert(mqtt_control_format(&value, state, sizeof(state)) == strlen(state));
    assert(strstr(state, "\"brightness\":50"));
    assert(parse(state, &value));
    assert(!mqtt_control_format(&value, state, 5));
    assert(parse("{\"program\":\"one\",\"effect\":\"STATIC\",\"effect_id\":0,"
                 "\"speed\":153,\"work_speed\":\"fast\"}", &value));
    assert(value.fields == (LED_CONTROL_MODE | LED_CONTROL_SPEED));
    assert(value.mode == 0 && value.speed == 153);
    for (int id = 113; id <= 128; ++id) {
        char command[40];
        snprintf(command, sizeof(command), "{\"effect_id\":%d}", id);
        assert(parse(command, &value) && value.mode == id);
        assert(mqtt_control_format(&value, state, sizeof(state)));
        assert(parse(state, &value) && value.mode == id);
    }
    const char *invalid[] = {
        "{\"program\":\"two\",\"effect_id\":0}", "{\"speed\":5,\"work_speed\":\"fast\"}",
        "{}", "{\"brightness\":101}", "{\"brightness\":01}", "{\"brightness\":-1}",
        "{\"speed\":1.0}", "{\"speed\":1,\"speed\":2}", "{\"effect\":\"missing\"}",
        "{\"effect\":\"STATIC\",\"effect_id\":1}", "{\"color\":{\"r\":0,\"g\":0}}",
        "{\"color\":{\"r\":0,\"g\":0,\"b\":0,\"r\":1}}", "{\"state\":\"ON\"}{}",
        "{\"state\":\"ON\",}", "{\"state\":\"ON\"", "{\"state\":false}", "{\"effect_id\":129}"
    };
    assert(parse("{\"state\":\"OFF\"}", &value));
    for (size_t i = 0; i < sizeof(invalid)/sizeof(*invalid); ++i) {
        assert(!parse(invalid[i], &value));
        assert(value.fields == LED_CONTROL_POWER && !value.on);
    }
    char large[MQTT_CONTROL_MAX + 1];
    memset(large, ' ', sizeof(large));
    assert(!mqtt_control_parse(large, sizeof(large), &value));
    http_control_command_t command;
    const char udp_open[] = "{\"realtime\":true,\"transport\":\"udp\"}";
    assert(http_control_parse(udp_open, sizeof(udp_open) - 1, &command) && command.udp_transport);
    assert(!mqtt_control_parse(udp_open, sizeof(udp_open) - 1, &value));
    const char datagram[] = "{\"version\":1,\"token\":\"0123456789abcdef0123456789abcdef\","
                           "\"session\":5,\"sequence\":9,\"keepalive\":true}";
    assert(udp_control_parse(datagram, sizeof(datagram) - 1, &command));
    assert(command.session == 5 && command.sequence == 9 && command.mod.op == MOD_NONE);
    assert(!http_control_parse(datagram, sizeof(datagram) - 1, &command));
    assert(!udp_control_parse(datagram, sizeof(datagram) - 2, &command));
    char frame[LED_UDP_MAX + 1];
    memset(frame, ' ', sizeof(frame));
    memcpy(frame, datagram, sizeof(datagram) - 1);
    assert(udp_control_parse(frame, LED_UDP_MAX, &command));
    assert(!udp_control_parse(frame, sizeof(frame), &command));
    const char prefix[] = "{\"version\":1,\"token\":\"0123456789abcdef0123456789abcdef\","
                          "\"session\":5,\"sequence\":9,";
    const char pulse[] = "\"mod\":{\"op\":\"upsert\",\"slot\":0,\"target\":\"speed\","
                         "\"mix\":\"add\",\"type\":\"pulse\",\"from\":0,\"peak\":80,"
                         "\"attack_ms\":30,\"hold_ms\":0,\"release_ms\":180,\"restart\":true}}";
    int size = snprintf(frame, sizeof(frame), "%s%s", prefix, pulse);
    assert(size > 0 && (size_t)size < sizeof(frame));
    assert(udp_control_parse(frame, (size_t)size, &command));
    assert(command.mod.spec.type == MOD_PULSE && command.mod.restart);
    size = snprintf(frame, sizeof(frame), "%s\"mod\":{\"op\":\"remove\",\"slot\":0}}", prefix);
    assert(size > 0 && (size_t)size < sizeof(frame));
    assert(!udp_control_parse(frame, (size_t)size, &command));
    const char join[] = "{\"realtime\":true,\"transport\":\"direct\",\"stream\":42,"
                        "\"token\":\"0123456789abcdef0123456789abcdef\"}";
    assert(http_control_parse(join, sizeof(join) - 1, &command) && command.direct && command.stream == 42);
    const char masked_join[] = "{\"realtime\":true,\"transport\":\"direct\",\"mask\":1}";
    assert(command.mask == DIRECT_ALL);
    assert(http_control_parse(masked_join, sizeof(masked_join) - 1, &command) && command.mask == DIRECT_SPEED);
    for (unsigned mask = 1; mask <= DIRECT_ALL; ++mask) {
        char group[128];
        const int length = snprintf(group, sizeof(group),
            "{\"realtime\":true,\"transport\":\"direct\",\"stream\":42,"
            "\"token\":\"0123456789abcdef0123456789abcdef\",\"mask\":%u}", mask);
        assert(length > 0 && (size_t)length < sizeof(group));
        assert(http_control_parse(group, (size_t)length, &command) && command.mask == mask);
    }
    const char zero_mask[] = "{\"realtime\":true,\"transport\":\"direct\",\"mask\":0}";
    const char bad_mask[] = "{\"realtime\":true,\"transport\":\"direct\",\"mask\":8}";
    assert(!http_control_parse(zero_mask, sizeof(zero_mask) - 1, &command));
    assert(!http_control_parse(bad_mask, sizeof(bad_mask) - 1, &command));
    const char incomplete[] = "{\"realtime\":true,\"transport\":\"direct\",\"stream\":42}";
    assert(!http_control_parse(incomplete, sizeof(incomplete) - 1, &command));
    const char direct[] = "{\"version\":1,\"stream\":42,\"token\":\"0123456789abcdef0123456789abcdef\","
                          "\"sequence\":1,\"speed\":120,\"brightness\":160,"
                          "\"color\":{\"r\":255,\"g\":128,\"b\":0}}";
    assert(!udp_control_parse(direct, sizeof(direct) - 1, &command));
    const char partial[] = "{\"version\":1,\"stream\":42,\"token\":\"0123456789abcdef0123456789abcdef\","
                           "\"sequence\":1,\"speed\":120}";
    assert(!udp_control_parse(partial, sizeof(partial) - 1, &command));
    puts("UDP protocol parsing and size limit PASS");
    puts("MQTT control parsing and state format PASS");
}
