/* ROCKET-001 HOST checks: strict /set parser, snapshot formatter, /get
 * matcher, brightness scale conversion and the program table. */
#include "mqtt_control.h"
#include "../../user_components/WS2812FX-idf/ws2812fx_modes.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static bool parse(const char *text, led_control_t *control)
{
    return mqtt_control_parse(text, strlen(text), control);
}

static void test_programs(void)
{
    const int modes[ROCKET_PROGRAM_COUNT] = {
        FX_MODE_STATIC, FX_MODE_BLINK, FX_MODE_BREATH, FX_MODE_COLOR_WIPE,
        FX_MODE_RAINBOW, FX_MODE_RAINBOW_CYCLE, FX_MODE_THEATER_CHASE,
        FX_MODE_TWINKLE, FX_MODE_FIREWORKS, FX_MODE_FIRE_FLICKER
    };
    for (int i = 0; i < ROCKET_PROGRAM_COUNT; ++i)
    {
        const char *name = mqtt_rocket_program_name(i);
        assert(name && mqtt_rocket_program_mode(i) == modes[i]);
        assert(mqtt_rocket_mode_for_program(name) == modes[i]);
        assert(strcmp(mqtt_rocket_program_for_mode(modes[i]), name) == 0);
        for (int j = 0; j < ROCKET_PROGRAM_COUNT; ++j)
            assert(i == j || modes[i] != modes[j]);
    }
    assert(mqtt_rocket_program_name(-1) == NULL);
    assert(mqtt_rocket_program_name(ROCKET_PROGRAM_COUNT) == NULL);
    assert(mqtt_rocket_program_mode(-1) == -1);
    assert(mqtt_rocket_program_mode(ROCKET_PROGRAM_COUNT) == -1);
    assert(mqtt_rocket_mode_for_program(NULL) == -1);
    assert(mqtt_rocket_mode_for_program("") == -1);
    assert(mqtt_rocket_mode_for_program("zero") == -1);
    assert(mqtt_rocket_mode_for_program("eleven") == -1);
    assert(mqtt_rocket_mode_for_program("ONE") == -1);
    assert(mqtt_rocket_mode_for_program("1") == -1);
    assert(mqtt_rocket_program_for_mode(-1) == NULL);
    assert(mqtt_rocket_program_for_mode(MODE_COUNT) == NULL);
    /* Modes outside the fixed table must not map to any program. */
    assert(mqtt_rocket_program_for_mode(FX_MODE_COLOR_WIPE_RANDOM) == NULL);
    assert(mqtt_rocket_program_for_mode(FX_MODE_SPARKLE) == NULL);
    assert(mqtt_rocket_program_for_mode(FX_MODE_GRADIENT) == NULL);
}

static void test_work_speed(void)
{
    const int speeds[ROCKET_WORK_SPEED_COUNT] = {0, 51, 102, 153, 204, 255};
    for (int i = 0; i < ROCKET_WORK_SPEED_COUNT; ++i)
    {
        const char *name = mqtt_rocket_work_speed_name(i);
        assert(name && mqtt_rocket_work_speed_value(i) == speeds[i]);
        assert(mqtt_rocket_speed_for_work_speed(name) == speeds[i]);
        assert(mqtt_rocket_work_speed_for_speed(speeds[i]) == i);
    }
    assert(mqtt_rocket_work_speed_name(-1) == NULL);
    assert(mqtt_rocket_work_speed_name(ROCKET_WORK_SPEED_COUNT) == NULL);
    assert(mqtt_rocket_work_speed_value(-1) == -1);
    assert(mqtt_rocket_work_speed_value(ROCKET_WORK_SPEED_COUNT) == -1);
    assert(mqtt_rocket_speed_for_work_speed(NULL) == -1);
    assert(mqtt_rocket_speed_for_work_speed("") == -1);
    assert(mqtt_rocket_speed_for_work_speed("quick") == -1);
    assert(mqtt_rocket_speed_for_work_speed("MIN") == -1);
    assert(mqtt_rocket_work_speed_for_speed(-1) == -1);
    assert(mqtt_rocket_work_speed_for_speed(256) == -1);
    /* Nearest level for every internal speed, ties resolved by order. */
    for (int s = 0; s <= 255; ++s)
    {
        int level = mqtt_rocket_work_speed_for_speed(s);
        assert(level >= 0 && level < ROCKET_WORK_SPEED_COUNT);
        int best = 0;
        for (int i = 1; i < ROCKET_WORK_SPEED_COUNT; ++i)
            if (abs(speeds[i] - s) < abs(speeds[best] - s))
                best = i;
        assert(level == best);
        int round = mqtt_rocket_work_speed_for_speed(mqtt_rocket_work_speed_value(level));
        assert(round == level);
    }
    assert(mqtt_rocket_work_speed_for_speed(127) == 2);  /* medium */
    assert(mqtt_rocket_work_speed_for_speed(128) == 3);  /* fast */
    assert(mqtt_rocket_work_speed_for_speed(200) == 4);  /* max */
}

static void test_brightness(void)
{
    assert(mqtt_rocket_brightness_from_percent(-1) == -1);
    assert(mqtt_rocket_brightness_from_percent(101) == -1);
    assert(mqtt_rocket_brightness_to_percent(-1) == -1);
    assert(mqtt_rocket_brightness_to_percent(256) == -1);
    const int expected[][2] = {{0, 0}, {1, 3}, {25, 64}, {49, 125},
                               {50, 128}, {75, 191}, {99, 252}, {100, 255}};
    for (size_t i = 0; i < sizeof(expected) / sizeof(*expected); ++i)
        assert(mqtt_rocket_brightness_from_percent(expected[i][0]) == expected[i][1]);
    int previous = -1;
    for (int p = 0; p <= 100; ++p)
    {
        int internal = mqtt_rocket_brightness_from_percent(p);
        assert(internal >= 0 && internal <= 255);
        assert(internal >= previous); /* monotonic */
        previous = internal;
        assert(mqtt_rocket_brightness_to_percent(internal) == p);
    }
    previous = -1;
    for (int b = 0; b <= 255; ++b)
    {
        int percent = mqtt_rocket_brightness_to_percent(b);
        assert(percent >= 0 && percent <= 100);
        assert(percent >= previous); /* monotonic */
        previous = percent;
        int round = mqtt_rocket_brightness_from_percent(percent);
        assert(round >= 0);
        assert(b - round <= 1 && round - b <= 1); /* no drift in either scale */
    }
}

static void test_parse(void)
{
    led_control_t value;
    /* Single commands from the confirmed cloud contract. */
    assert(parse("{\"state\":\"OFF\"}", &value) &&
           value.fields == LED_CONTROL_POWER && !value.on);
    assert(parse("{\"state\":\"ON\"}", &value) &&
           value.fields == LED_CONTROL_POWER && value.on);
    assert(parse("{\"brightness\":49}", &value) &&
           value.fields == LED_CONTROL_BRIGHTNESS && value.brightness == 125);
    assert(parse("{\"color\":{\"r\":0,\"g\":255,\"b\":149}}", &value) &&
           value.fields == LED_CONTROL_COLOR && value.color == 0x00ff95);
    assert(parse("{\"color\":{\"b\":149,\"r\":0,\"g\":255}}", &value) &&
           value.color == 0x00ff95); /* any channel order */
    assert(parse("{\"program\":\"one\"}", &value) &&
           value.fields == LED_CONTROL_MODE && value.mode == FX_MODE_STATIC);
    assert(parse("{\"program\":\"ten\"}", &value) &&
           value.mode == FX_MODE_FIRE_FLICKER);
    assert(parse("{\"work_speed\":\"min\"}", &value) &&
           value.fields == LED_CONTROL_SPEED && value.speed == 0);
    assert(parse("{\"work_speed\":\"turbo\"}", &value) &&
           value.speed == 255);
    assert(parse("{\"work_speed\":\"fast\"}", &value) &&
           value.speed == 153);
    /* Boundary brightness values. */
    assert(parse("{\"brightness\":0}", &value) && value.brightness == 0);
    assert(parse("{\"brightness\":1}", &value) && value.brightness == 3);
    assert(parse("{\"brightness\":50}", &value) && value.brightness == 128);
    assert(parse("{\"brightness\":99}", &value) && value.brightness == 252);
    assert(parse("{\"brightness\":100}", &value) && value.brightness == 255);
    /* Combined command applies atomically as one control object. */
    assert(parse("{\"state\":\"ON\",\"brightness\":75,\"color\":{\"r\":255,\"g\":128,\"b\":0},"
                 "\"program\":\"six\",\"work_speed\":\"max\"}", &value));
    assert(value.fields == 31 && value.on && value.brightness == 191 &&
           value.color == 0xff8000 && value.mode == FX_MODE_RAINBOW_CYCLE &&
           value.speed == 204);
    /* JSON whitespace between tokens. */
    assert(parse("{ \"state\" : \"ON\" , \"brightness\" : 49 }", &value) &&
           value.fields == (LED_CONTROL_POWER | LED_CONTROL_BRIGHTNESS));
    /* Repeated delivery is safe: parsing is pure. */
    led_control_t again;
    assert(parse("{\"program\":\"three\"}", &value) && parse("{\"program\":\"three\"}", &again) &&
           value.mode == again.mode && value.fields == again.fields);

    static const char *const invalid[] = {
        "{}",                                  /* empty command */
        "{\"state\":\"AUTO\"}",                 /* unknown state */
        "{\"state\":true}",                     /* wrong type */
        "{\"brightness\":\"50\"}",              /* wrong type */
        "{\"brightness\":-1}",                  /* negative */
        "{\"brightness\":4.5}",                 /* fractional */
        "{\"brightness\":101}",                 /* out of range */
        "{\"brightness\":05}",                  /* leading zero */
        "{\"brightness\":1,\"brightness\":2}",  /* duplicate key */
        "{\"state\":\"ON\",\"state\":\"OFF\"}", /* duplicate key */
        "{\"color\":{\"r\":0,\"g\":0}}",        /* incomplete RGB */
        "{\"color\":{\"r\":0,\"g\":0,\"b\":0,\"r\":1}}", /* duplicate channel */
        "{\"color\":{\"r\":256,\"g\":0,\"b\":0}}",       /* out of range */
        "{\"color\":[0,0,0]}",                  /* wrong type */
        "{\"color\":{\"x\":0,\"g\":0,\"b\":0}}", /* unknown channel */
        "{\"program\":\"eleven\"}",             /* unknown program */
        "{\"program\":\"first\"}",              /* localized name */
        "{\"program\":\"one\",\"program\":\"two\"}",     /* duplicate key */
        "{\"work_speed\":\"quick\"}",            /* unknown level */
        "{\"work_speed\":\"min\",\"work_speed\":\"max\"}", /* duplicate key */
        "{\"work_speed\":3}",                    /* wrong type */
        "{\"program\":1}",                      /* wrong type */
        "{\"state\":\"ON\",}",                  /* trailing comma */
        "{\"state\":\"ON\"",                    /* truncated */
        "{\"state\":\"ON\"}}",                  /* trailing data */
        "{\"state\":\"ON\"} {\"state\":\"OFF\"}", /* trailing data */
        "ON",                                   /* not an object */
        "[]",                                   /* not an object */
        "",                                     /* empty */
        "   "                                   /* whitespace only */
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
    {
        led_control_t rejected = {.fields = 0xABCD};
        assert(!parse(invalid[i], &rejected));
        assert(rejected.fields == 0xABCD); /* no partial application */
    }
    /* Oversized message. */
    char large[MQTT_CONTROL_MAX + 1];
    memset(large, ' ', sizeof(large));
    large[0] = '{';
    large[MQTT_CONTROL_MAX] = '}';
    assert(!mqtt_control_parse(large, sizeof(large), &value));
    /* Embedded NUL. */
    const char binary[] = "{\"state\":\"ON\"\0,\"brightness\":1}";
    assert(!mqtt_control_parse(binary, sizeof(binary) - 1, &value));
    assert(!mqtt_control_parse(NULL, 5, &value));
    assert(!parse("{\"state\":\"ON\"}", NULL));
}

static void test_format(void)
{
    char text[160];
    led_control_t value = {.fields = 31, .mode = FX_MODE_RAINBOW, .color = 0x00ff95,
                           .brightness = 125, .speed = 128, .on = true};
    size_t length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(length == strlen(text));
    assert(strcmp(text, "{\"state\":\"ON\",\"brightness\":49,"
                        "\"color\":{\"r\":0,\"g\":255,\"b\":149},\"program\":\"five\","
                        "\"work_speed\":\"fast\"}") == 0);
    /* An effect outside the table omits only the program field. */
    value.mode = FX_MODE_SPARKLE;
    length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(strcmp(text, "{\"state\":\"ON\",\"brightness\":49,"
                        "\"color\":{\"r\":0,\"g\":255,\"b\":149},"
                        "\"work_speed\":\"fast\"}") == 0);
    /* Power off, speed boundaries and nearest-level rounding. */
    value = (led_control_t){.fields = 31, .mode = FX_MODE_STATIC, .color = 0,
                            .brightness = 0, .speed = 0, .on = false};
    length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(strcmp(text, "{\"state\":\"OFF\",\"brightness\":0,"
                        "\"color\":{\"r\":0,\"g\":0,\"b\":0},\"program\":\"one\","
                        "\"work_speed\":\"min\"}") == 0);
    value.brightness = 255;
    value.speed = 255;
    length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(strstr(text, "\"brightness\":100") && strstr(text, "\"work_speed\":\"turbo\"") &&
           strstr(text, "\"state\":\"OFF\""));
    value.speed = 200;
    length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(strstr(text, "\"work_speed\":\"max\""));
    value.speed = 127;
    length = mqtt_rocket_format(&value, text, sizeof(text));
    assert(strstr(text, "\"work_speed\":\"medium\""));
    for (int id = FX_MODE_SPATIAL_VERTICAL; id <= FX_MODE_SPATIAL_LINE_HORIZONTAL; ++id) {
        value.mode = id;
        assert(mqtt_rocket_program_for_mode(id) == NULL);
        assert(mqtt_rocket_format(&value, text, sizeof(text)) && !strstr(text, "\"program\""));
    }
    /* Invalid snapshots. */
    assert(mqtt_rocket_format(NULL, text, sizeof(text)) == 0);
    value.speed = 128;
    value.brightness = 256;
    assert(mqtt_rocket_format(&value, text, sizeof(text)) == 0);
    value.brightness = 128;
    value.speed = -1;
    assert(mqtt_rocket_format(&value, text, sizeof(text)) == 0);
    value.speed = 256;
    assert(mqtt_rocket_format(&value, text, sizeof(text)) == 0);
    value.speed = 128;
    value.mode = -1;
    assert(mqtt_rocket_format(&value, text, sizeof(text)) == 0);
    value.mode = MODE_COUNT;
    assert(mqtt_rocket_format(&value, text, sizeof(text)) == 0);
    value.mode = FX_MODE_STATIC;
    assert(mqtt_rocket_format(&value, text, 4) == 0);
    /* Round-trip: the parser accepts every formatted snapshot. */
    const char *const snapshots[] = {
        "{\"state\":\"ON\",\"brightness\":49,\"color\":{\"r\":0,\"g\":255,\"b\":149},"
        "\"program\":\"five\",\"work_speed\":\"fast\"}",
        "{\"state\":\"OFF\",\"brightness\":0,\"color\":{\"r\":0,\"g\":0,\"b\":0},"
        "\"work_speed\":\"min\"}",
        "{\"state\":\"ON\",\"brightness\":100,\"color\":{\"r\":255,\"g\":255,\"b\":255},"
        "\"program\":\"ten\",\"work_speed\":\"turbo\"}"};
    for (size_t i = 0; i < sizeof(snapshots) / sizeof(*snapshots); ++i)
        assert(parse(snapshots[i], &value));
}

static void test_get_requests(void)
{
    assert(mqtt_rocket_get_request("", 0));
    assert(mqtt_rocket_get_request("{}", 2));
    assert(mqtt_rocket_get_request("{ }", 3));
    assert(mqtt_rocket_get_request(" {\t\r\n}\n ", 8));
    assert(mqtt_rocket_get_request("{  }", 4));
    assert(mqtt_rocket_get_request(" {}", 3)); /* JSON whitespace is legal */
    assert(mqtt_rocket_get_request("{} ", 3));
    static const char *const invalid[] = {
        "{",     "}",     "}{" ,   "{}{}",  "{a}",   "{\"state\":\"ON\"}",
        "[{}]",  "  ",    "x",     "{ }x",  "{\t"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        assert(!mqtt_rocket_get_request(invalid[i], strlen(invalid[i])));
    assert(!mqtt_rocket_get_request(NULL, 0));
    const char binary[] = "{}\0";
    assert(!mqtt_rocket_get_request(binary, 3));
    char large[MQTT_CONTROL_MAX + 1];
    memset(large, '{', sizeof(large));
    assert(!mqtt_rocket_get_request(large, sizeof(large)));
}

int main(void)
{
    test_programs();
    test_work_speed();
    test_brightness();
    test_parse();
    test_format();
    test_get_requests();
    puts("PASS Rocket adapter: parser, programs, work_speed levels, brightness scale, "
         "snapshots, /get requests");
}
