#include "mqtt_control.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool parse(const char *text, led_control_t *control)
{
    return mqtt_control_parse(text, strlen(text), control);
}

int main(void)
{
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
    const char *legacy_open[] = {
        "{\"realtime\":true,\"transport\":\"udp\"}",
        "{\"realtime\":true,\"transport\":\"direct\",\"mask\":1}"
    };
    for (size_t i = 0; i < sizeof(legacy_open)/sizeof(*legacy_open); ++i)
        assert(!http_control_parse(legacy_open[i], strlen(legacy_open[i]), &command));
    const char *http[] = {
        "{\"realtime\":true}",
        "{\"realtime\":true,\"session\":7,\"sequence\":1,\"speed\":120}",
        "{\"realtime\":true,\"session\":7,\"sequence\":2,\"keepalive\":true}",
        "{\"realtime\":true,\"session\":7,\"sequence\":3,\"mod\":{\"op\":\"remove\",\"slot\":0}}",
        "{\"realtime\":false,\"session\":7}"
    };
    for (size_t i = 0; i < sizeof(http)/sizeof(*http); ++i)
        assert(http_control_parse(http[i], strlen(http[i]), &command));
    puts("HTTP realtime and Local generators parsing PASS");
    puts("MQTT control parsing and state format PASS");
}
