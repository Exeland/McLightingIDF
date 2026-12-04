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
    assert(parse("{\"state\":\"ON\",\"brightness\":128,\"speed\":100,"
                 "\"color\":{\"r\":255,\"g\":0,\"b\":128},\"effect\":\"STATIC\",\"effect_id\":0}", &value));
    assert(value.fields == 31 && value.on && value.color == 0xff0080);
    char state[160];
    assert(mqtt_control_format(&value, false, state, sizeof(state)) == strlen(state));
    assert(parse(state, &value));
    assert(mqtt_control_format(&value, true, state, sizeof(state)) == strlen(state));
    assert(strcmp(state, "{\"state\":\"ON\"}") == 0);
    assert(!mqtt_control_format(&value, false, state, 5));
    const char *invalid[] = {
        "{}", "{\"brightness\":256}", "{\"brightness\":01}", "{\"brightness\":-1}",
        "{\"speed\":1.0}", "{\"speed\":1,\"speed\":2}", "{\"effect\":\"missing\"}",
        "{\"effect\":\"STATIC\",\"effect_id\":1}", "{\"color\":{\"r\":0,\"g\":0}}",
        "{\"color\":{\"r\":0,\"g\":0,\"b\":0,\"r\":1}}", "{\"state\":\"ON\"}{}",
        "{\"state\":\"ON\",}", "{\"state\":\"ON\"", "{\"state\":false}"
    };
    assert(parse("{\"state\":\"OFF\"}", &value));
    for (size_t i = 0; i < sizeof(invalid)/sizeof(*invalid); ++i) {
        assert(!parse(invalid[i], &value));
        assert(value.fields == LED_CONTROL_POWER && !value.on);
    }
    char large[MQTT_CONTROL_MAX + 1];
    memset(large, ' ', sizeof(large));
    assert(!mqtt_control_parse(large, sizeof(large), &value));
    puts("MQTT control parsing and state format PASS");
}
