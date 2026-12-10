/*
 * McLighting_main.cpp
 * Created on: Oct 19, 2021
 * Author: exeland
 */
#include <stdio.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_spi_flash.h"
#include "esp_err.h"
#include "esp_log.h"
#include "app_storage.h"
#include "../user_components/settings/settings.h"
#include "../user_components/json_maker/json_maker.h"
#include "../user_components/wifi_manager/wifi_manager.h"
#include "../user_components/shell/shell.h"
#include "../user_components/ota_http_updater/ota_http_updater.h"
#include "definitions.h"
#include "led_animator.h"
#include "../user_components/settings/mqtt_settings.h"
#include "../user_components/mqtt_control/mqtt_service.h"
#include "led_map.h"
#if defined(GPIO_BUTTON_X)
#include "../user_components/button/button.h"
#endif

#define BUTTON_TASK_STACK 1024U
#define BUTTON_ADJUST_MS 50U
#define BUTTON_BLINK_MS 60U
#define FACTORY_RESET_MS 5000U
#define FACTORY_POLL_MS 100U

#if defined(LEDRGB)
typedef int RGBColor;
enum { COLOR_OFF = 0, COLOR_RED = 1, COLOR_GREEN = 2,
       COLOR_BLUE = 4, COLOR_WHITE = 7 };
#endif
#if defined(GPIO_BUTTON_X)
typedef enum { MENU_INC_COLOR, MENU_INC_BRIGHT, MENU_INC_SPEED, MENU_COUNT } menu_t;
#endif

static const char TAG[] = "main";
#if defined(LEDRGB)
static const gpio_config_t rgbled_io_conf = {
    .pin_bit_mask = (1ULL << GPIO_LEDRGB_R) | (1ULL << GPIO_LEDRGB_G) | (1ULL << GPIO_LEDRGB_B),
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE
};
static_assert(GPIO_LEDRGB_R != GPIO_NUM_2 && GPIO_LEDRGB_G != GPIO_NUM_2 && GPIO_LEDRGB_B != GPIO_NUM_2,
              "GPIO2 is reserved for UART1 WS2812 output");
#endif
#if defined(GPIO_BUTTON_X)
static const gpio_config_t gpio_button_conf = {
    .pin_bit_mask = (1ULL << GPIO_BUTTON_X),
    .mode = GPIO_MODE_INPUT,
    .pull_up_en = GPIO_PULLUP_ENABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE
};
static_assert(GPIO_BUTTON_X != GPIO_NUM_2, "GPIO2 is reserved for UART1 WS2812 output");
static uint8_t button_state[BOARD_BTNS_CNT];
#endif

static TickType_t ms_ticks(uint32_t ms)
{
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    return ticks ? ticks : 1;
}

// Преобразование HSV -> RGB
void HSVtoRGB(uint8_t h, uint8_t s, uint8_t v, int &r, int &g, int &b) {
    uint8_t region, remainder, p, q, t;

    if (s == 0) {
        // Если насыщенность равна 0, цвет - оттенок серого
        r = g = b = v;
        return;
    }

    region = h / 43;          // Делим оттенок на 6 регионов (43 = 256/6)
    remainder = (h - (region * 43)) * 6; // Остаток для интерполяции

    p = (v * (255 - s)) / 255;
    q = (v * (255 - ((s * remainder) / 255))) / 255;
    t = (v * (255 - ((s * (255 - remainder)) / 255))) / 255;

    switch (region) {
        case 0:
            r = v; g = t; b = p;
            break;
        case 1:
            r = q; g = v; b = p;
            break;
        case 2:
            r = p; g = v; b = t;
            break;
        case 3:
            r = p; g = q; b = v;
            break;
        case 4:
            r = t; g = p; b = v;
            break;
        default:
            r = v; g = p; b = q;
            break;
    }
}

// Преобразование RGB -> HSV
void RGBtoHSV(int r, int g, int b, uint8_t &h, uint8_t &s, uint8_t &v) {
    r = r < 0 ? 0 : (r > 255 ? 255 : r);
    g = g < 0 ? 0 : (g > 255 ? 255 : g);
    b = b < 0 ? 0 : (b > 255 ? 255 : b);
    uint8_t max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    uint8_t min = r < g ? (r < b ? r : b) : (g < b ? g : b);
    uint8_t delta = max - min;

    // Вычисляем Value
    v = max;

    // Вычисляем Saturation
    if (max == 0) {
        s = 0;
        h = 0; // Для черного оттенок не определен
        return;
    }
    s = (delta * 255) / max;

    // Вычисляем Hue
    if (delta == 0) {
        h = 0; // Для серого оттенок не определен
    } else if (max == r) {
        h = 43 * (g - b) / delta;
    } else if (max == g) {
        h = 85 + 43 * (b - r) / delta;
    } else { // max == b
        h = 171 + 43 * (r - g) / delta;
    }

// uint8_t conversion wraps negative hue into the 0..255 range.
}


#if defined(LEDRGB)
void set_rgb_color(RGBColor color)
{
    gpio_set_level(GPIO_LEDRGB_R, (color >> 0) & 1);
    gpio_set_level(GPIO_LEDRGB_G, (color >> 1) & 1);
    gpio_set_level(GPIO_LEDRGB_B, (color >> 2) & 1);
}

/* Blocking helper used only for the bounded startup indication. */
void rgb_blink(RGBColor color, int period_ms, int blink_count)
{
    if (period_ms <= 0 || blink_count <= 0) return;
    for (int i = 0; i < blink_count; ++i) {
        set_rgb_color(color);
        vTaskDelay(ms_ticks((uint32_t)period_ms / 2));
        set_rgb_color(COLOR_OFF);
        vTaskDelay(ms_ticks((uint32_t)period_ms / 2));
    }
}
#endif

#if defined(GPIO_BUTTON_X)
/* Callback is expected in task context (buttons_Scan), not an ISR. */
void button_send_Message(t_hmi_button state)
{
    if (state.parts.num > 0 && state.parts.num <= BOARD_BTNS_CNT) {
        taskENTER_CRITICAL();
        button_state[state.parts.num - 1] = state.parts.state;
        taskEXIT_CRITICAL();
    }
}

bool button_pressed(uint8_t btn)
{
    return btn == 1 && gpio_get_level(GPIO_BUTTON_X) == 0;
}

static uint8_t consume_button(void)
{
    uint8_t event;
    taskENTER_CRITICAL();
    event = button_state[0];
    button_state[0] = 0;
    taskEXIT_CRITICAL();
    return event;
}

static void button_task(void *arg)
{
    (void)arg;
    menu_t menu = MENU_INC_COLOR;
    bool adjusting = false;
    bool wait_release = button_pressed(1); /* Ignore a held reset button. */
    if (!wait_release) buttons_Init();
    TickType_t last_adjust = 0;
    TickType_t scan_tick = xTaskGetTickCount();
    uint8_t hue = 0, saturation = 0, value = 0;
#if defined(LEDRGB)
    RGBColor blink_color = COLOR_OFF;
    unsigned blink_steps = 0;
    TickType_t last_blink = 0;
#endif

    for (;;) {
        if (wait_release) {
            if (!button_pressed(1)) {
                wait_release = false;
                buttons_Init();
                (void)consume_button();
            }
        } else {
            buttons_Scan();
            const uint8_t event = consume_button();
            const TickType_t now = xTaskGetTickCount();
            if (adjusting && !button_pressed(1)) {
                adjusting = false;
                /* Re-arm only after release; ignore release event from hold. */
#if defined(LEDRGB)
                set_rgb_color(COLOR_OFF);
#endif
            } else if (adjusting) {
                if ((TickType_t)(now - last_adjust) >= ms_ticks(BUTTON_ADJUST_MS)) {
                    last_adjust = now;
                    if (menu == MENU_INC_COLOR) {
                        int r, g, b;
                        ++hue;
                        HSVtoRGB(hue, saturation, value, r, g, b);
                        led_animator_setcolor(r, g, b);
                    } else if (menu == MENU_INC_BRIGHT) {
                        led_animator_setbrightness((led_animator_getbrightness() + 1) % 256);
                    } else if (menu == MENU_INC_SPEED) {
                        led_animator_setspeed((led_animator_getspeed() + 1) % 256);
                    }
                }
            } else if (event == KEY_CLICK) {
                const int modes = led_animator_mode_count();
                if (modes > 0) led_animator_setmode((led_animator_getmode() + 1) % modes);
#if defined(LEDRGB)
                blink_color = COLOR_GREEN;
                blink_steps = 3;
                last_blink = now;
                set_rgb_color(blink_color);
#endif
            } else if (event == KEY_DCLICK) {
                menu = (menu_t)((menu + 1) % MENU_COUNT);
#if defined(LEDRGB)
                blink_color = COLOR_BLUE;
                blink_steps = 3;
                last_blink = now;
                set_rgb_color(blink_color);
#endif
            } else if (event == KEY_LONG && button_pressed(1)) {
                adjusting = true;
                last_adjust = now - ms_ticks(BUTTON_ADJUST_MS);
                if (menu == MENU_INC_COLOR) {
                    int r, g, b;
                    led_animator_getcolor(&r, &g, &b);
                    RGBtoHSV(r, g, b, hue, saturation, value);
                }
#if defined(LEDRGB)
                blink_steps = 0;
                set_rgb_color(COLOR_BLUE);
#endif
            }
#if defined(LEDRGB)
            if (!adjusting && blink_steps &&
                (TickType_t)(now - last_blink) >= ms_ticks(BUTTON_BLINK_MS / 2)) {
                last_blink = now;
                set_rgb_color((blink_steps & 1U) ? COLOR_OFF : blink_color);
                --blink_steps;
            }
#endif
        }
        vTaskDelayUntil(&scan_tick, BTN_DELAY_SCAN);
    }
}

static bool factory_reset_requested(void)
{
    if (!button_pressed(1)) return false;
    const TickType_t start = xTaskGetTickCount();
#if defined(LEDRGB)
    set_rgb_color(COLOR_RED);
#endif
    while (button_pressed(1)) {
        if ((TickType_t)(xTaskGetTickCount() - start) >= ms_ticks(FACTORY_RESET_MS)) {
#if defined(LEDRGB)
            set_rgb_color(COLOR_OFF);
#endif
            return true;
        }
        vTaskDelay(ms_ticks(FACTORY_POLL_MS));
    }
#if defined(LEDRGB)
    set_rgb_color(COLOR_OFF);
#endif
    return false;
}
#endif

static bool gpio_setup_checked(void)
{
#if defined(LEDRGB)
    if (gpio_config(&rgbled_io_conf) != ESP_OK) return false;
    set_rgb_color(COLOR_OFF);
#endif
#if defined(GPIO_BUTTON_X)
    if (gpio_config(&gpio_button_conf) != ESP_OK) return false;
#endif
    return true;
}

/* Keep legacy functions if referenced elsewhere. */
void gpio_setup(void)
{
    if (!gpio_setup_checked()) ESP_LOGE(TAG, "GPIO setup failed");
}

static bool setup_checked(void)
{
    if (!gpio_setup_checked()) {
        ESP_LOGE(TAG, "GPIO setup failed");
        return false;
    }
    bool reset = false;
#if defined(GPIO_BUTTON_X)
    reset = factory_reset_requested();
#endif
    const esp_err_t err = app_storage_init();
    if (err != ESP_OK) {
        /* Do not silently erase the whole partition (other namespaces). */
        ESP_LOGE(TAG, "NVS init failed: %d; partition recovery required", (int)err);
        return false;
    }
    if (!(reset ? settings_factory_reset() : settings_init())) {
        ESP_LOGE(TAG, "Settings unavailable after initialization or reset");
        return false;
    }
    const bool mqtt_storage_ready = !reset || mqtt_settings_reset() == ESP_OK;
    if (!mqtt_storage_ready)
        ESP_LOGE(TAG, "Could not clear MQTT settings");
    const esp_err_t map_status = led_map_init(settings_get()->leds.cnt);
    if (map_status != ESP_OK) {
        ESP_LOGW(TAG, "LED map unavailable: %d", (int)map_status);
    }
#if defined(LEDRGB)
    if (reset) rgb_blink(COLOR_RED, 500, 3);
#endif
    if (!led_animator_init_checked()) {
        ESP_LOGE(TAG, "Animator init failed");
        return false;
    }
    json_maker_init();
    shell_init();
#if defined(GPIO_BUTTON_X)
    if (xTaskCreate(button_task, "button_task", BUTTON_TASK_STACK, NULL,
                    tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        /* Lighting and network can still work without the physical button. */
        ESP_LOGE(TAG, "Button task creation failed");
    }
#endif
    if (mqtt_storage_ready) mqtt_service_init();
    wifi_manager_start();
    return true;
}

void setup(void)
{
    if (!setup_checked()) ESP_LOGE(TAG, "Application startup aborted");
}

extern "C" void app_reboot(void)
{
    led_animator_quiesce_output();
    /* Preserve network shutdown contract; caller must not be HTTP server task. */
    wifi_manager_destroy();
    esp_restart();
}

extern "C" void app_main(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    ESP_LOGI(TAG, "ESP8266: %d core(s), revision %d", chip_info.cores, chip_info.revision);
    ESP_LOGI(TAG, "%u MB %s flash", (unsigned)(spi_flash_get_chip_size() / (1024U * 1024U)),
             (chip_info.features & CHIP_FEATURE_EMB_FLASH) ? "embedded" : "external");
    CheckOTAUpdate();
    setup();
}
