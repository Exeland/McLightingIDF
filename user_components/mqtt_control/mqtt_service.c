/*
 * @FilePath: mqtt_service.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "mqtt_service.h"
#include "mqtt_control.h"
#include "../settings/mqtt_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_system.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#define SUPERVISOR_STACK 3072
#define MQTT_TAG "mqtt_ctl"

typedef struct
{
    bool connected, rocket;
    unsigned request;
    int ack[2];
    int expected_ack[2];
    bool awaiting[2];
    char topic_set[144], topic_get[144], topic_state[144], topic_available[144];
    char input[MQTT_CONTROL_MAX];
    int used, total;
    bool ready, assembling, reading, get;
    uint32_t command_generation;
    uint32_t revision;
#ifdef MQTT_RESOURCE_DIAGNOSTICS
    UBaseType_t sdk_hwm;
#endif
} session_t;

static TaskHandle_t supervisor;
static bool enabled, paused, sta_ready, finished, stop_supervisor;
static uint32_t generation, config_revision;
static const char *status = "DISABLED";
static const char *error = "";

#ifdef MQTT_RESOURCE_DIAGNOSTICS
static void log_resources(const char *phase, unsigned supervisor_hwm, unsigned sdk_hwm)
{
    ESP_LOGI("mqtt_resources", "%s heap=%lu min_heap=%lu mqtt_ctl_hwm=%u mqtt_task_hwm=%u",
             phase, (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size(), supervisor_hwm, sdk_hwm);
}
#endif

static void set_status(const char *value)
{
    taskENTER_CRITICAL();
    status = value;
    if (strcmp(value, "ERROR") == 0)
        error = "service";
    else
        error = "";
    taskEXIT_CRITICAL();
}

const char *mqtt_service_error(void)
{
    taskENTER_CRITICAL();
    const char *value = error;
    taskEXIT_CRITICAL();
    return value;
}

const char *mqtt_service_status(void)
{
    taskENTER_CRITICAL();
    const char *value = status;
    taskEXIT_CRITICAL();
    return value;
}

void mqtt_service_configured(bool active)
{
    taskENTER_CRITICAL();
    enabled = active;
    if (!active && supervisor)
        stop_supervisor = true;
    ++config_revision;
    ++generation;
    status = active ? "CONNECTING" : "DISABLED";
    error = "";
    taskEXIT_CRITICAL();
}

void mqtt_service_init(void)
{
#ifdef MQTT_RESOURCE_DIAGNOSTICS
    log_resources("init", 0, 0);
#endif
    mqtt_settings_t *cfg = calloc(1, sizeof(*cfg));
    if (!cfg || mqtt_settings_read(cfg) != ESP_OK)
        set_status("ERROR");
    else
        mqtt_service_configured(cfg->enabled);
    free(cfg);
}

void mqtt_service_sta_lost(void)
{
    taskENTER_CRITICAL();
    sta_ready = false;
    ++config_revision;
    ++generation;
    taskEXIT_CRITICAL();
}

void mqtt_service_sta_ready(void)
{
    taskENTER_CRITICAL();
    sta_ready = true;
    taskEXIT_CRITICAL();
}

void mqtt_service_pause(bool pause)
{
    taskENTER_CRITICAL();
    if (paused != pause)
    {
        paused = pause;
        ++generation;
        ++config_revision;
    }
    taskEXIT_CRITICAL();
}

bool mqtt_service_device_id(char out[24])
{
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK)
        return false;
    snprintf(out, 24, "mclighting-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return true;
}

static bool active(uint32_t revision)
{
    taskENTER_CRITICAL();
    bool result = enabled && sta_ready && !paused && config_revision == revision;
    taskEXIT_CRITICAL();
    return result;
}

static void set_current_status(uint32_t revision, const char *value, const char *reason)
{
    taskENTER_CRITICAL();
    if (enabled && config_revision == revision)
    {
        status = value;
        error = reason;
    }
    taskEXIT_CRITICAL();
}

static bool topic_is(esp_mqtt_event_handle_t event, const char *topic)
{
    return event->topic && event->topic_len == (int)strlen(topic) &&
           !memcmp(event->topic, topic, event->topic_len);
}

static esp_err_t event_callback(esp_mqtt_event_handle_t ev)
{
    session_t *s = ev->user_context;
#ifdef MQTT_RESOURCE_DIAGNOSTICS
    // These events are dispatched by the SDK receive task.
    bool sample_sdk = ev->event_id == MQTT_EVENT_CONNECTED ||
                      ev->event_id == MQTT_EVENT_DATA || ev->event_id == MQTT_EVENT_SUBSCRIBED;
    UBaseType_t sdk_hwm = sample_sdk ? uxTaskGetStackHighWaterMark(NULL) : 0;
#endif
    bool get = false, set = false;
    if (ev->event_id == MQTT_EVENT_DATA && ev->current_data_offset == 0)
    {
        get = topic_is(ev, s->topic_get);
        set = topic_is(ev, s->topic_set);
    }
    taskENTER_CRITICAL();
#ifdef MQTT_RESOURCE_DIAGNOSTICS
    if (sample_sdk)
        s->sdk_hwm = sdk_hwm;
#endif
    if (s->revision != config_revision)
    {
        if (ev->event_id == MQTT_EVENT_DISCONNECTED)
            s->connected = false;
        taskEXIT_CRITICAL();
        return ESP_OK;
    }
    if (ev->event_id == MQTT_EVENT_CONNECTED || ev->event_id == MQTT_EVENT_DISCONNECTED ||
        ev->event_id == MQTT_EVENT_ERROR)
    {
        ++generation;
        s->connected = ev->event_id == MQTT_EVENT_CONNECTED;
        s->assembling = s->ready = s->get = false;
        s->awaiting[0] = s->awaiting[1] = false;
        ++s->request;
        if (enabled)
        {
            if (s->connected)
            {
                status = "CONNECTING";
                error = "";
                ESP_LOGI(MQTT_TAG, "broker connected");
            }
            else if (ev->event_id == MQTT_EVENT_ERROR)
            {
                status = "ERROR";
                error = ev->error_handle && ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED
                            ? "refused"
                            : "transport";
                ESP_LOGE(MQTT_TAG, "connection error: %s", error);
            }
            else if (!error[0])
                status = "DISCONNECTED";
            if (ev->event_id == MQTT_EVENT_DISCONNECTED)
                ESP_LOGI(MQTT_TAG, "disconnected");
        }
    }
    else if (ev->event_id == MQTT_EVENT_SUBSCRIBED)
    {
        for (unsigned i = 0; i < 2; ++i)
            if (s->awaiting[i] &&
                (s->expected_ack[i] < 0 || s->expected_ack[i] == ev->msg_id) &&
                (i == 0 || s->ack[0] != ev->msg_id))
            {
                s->ack[i] = ev->msg_id;
                break;
            }
    }
    else if (ev->event_id == MQTT_EVENT_DATA && s->connected && enabled && sta_ready && !paused)
    {
        if (ev->current_data_offset == 0)
        {
            /* Rocket /get requests carry an empty JSON object instead of an
             * empty payload, so they take the same assembly path as /set. */
            s->assembling = (set || (get && s->rocket && ev->total_data_len > 0)) &&
                            !s->ready && !s->reading &&
                            ev->total_data_len > 0 && ev->total_data_len <= MQTT_CONTROL_MAX;
            if (s->assembling)
            {
                s->used = 0;
                s->total = ev->total_data_len;
                s->command_generation = generation;
                s->get = get;
            }
            if (get && ev->total_data_len == 0)
                ++s->request;
        }
        if (s->assembling)
        {
            if (s->command_generation != generation || s->used != ev->current_data_offset ||
                s->total != ev->total_data_len || ev->data_len < 0 ||
                ev->data_len > s->total - s->used || (ev->data_len && !ev->data))
            {
                s->assembling = false;
            }
            else
            {
                if (ev->data_len)
                    memcpy(s->input + s->used, ev->data, ev->data_len);
                s->used += ev->data_len;
                if (s->used == s->total)
                {
                    s->assembling = false;
                    s->ready = true;
                }
            }
        }
    }
    taskEXIT_CRITICAL();
    return ESP_OK;
}

static bool session_current(session_t *s, uint32_t epoch)
{
    taskENTER_CRITICAL();
    bool current = s->connected && generation == epoch;
    taskEXIT_CRITICAL();
    return current;
}

static bool subscribe(esp_mqtt_client_handle_t client, session_t *s, unsigned index,
                      const char *topic, uint32_t epoch, uint32_t revision)
{
    taskENTER_CRITICAL();
    if (generation != epoch || config_revision != revision || !s->connected)
    {
        taskEXIT_CRITICAL();
        return false;
    }
    s->ack[index] = -1;
    s->expected_ack[index] = -1;
    s->awaiting[index] = true;
    taskEXIT_CRITICAL();
    int id = esp_mqtt_client_subscribe(client, topic, 0);
    taskENTER_CRITICAL();
    s->expected_ack[index] = id;
    taskEXIT_CRITICAL();
    TickType_t start = xTaskGetTickCount();
    bool matched = false;
    while (id >= 0 && active(revision) && session_current(s, epoch) &&
           (TickType_t)(xTaskGetTickCount() - start) < pdMS_TO_TICKS(10000))
    {
        taskENTER_CRITICAL();
        matched = generation == epoch && s->ack[index] == id;
        taskEXIT_CRITICAL();
        if (matched)
            break;
        vTaskDelay(1);
    }
    taskENTER_CRITICAL();
    s->awaiting[index] = false;
    taskEXIT_CRITICAL();
    return matched;
}

static void serve(esp_mqtt_client_handle_t client, session_t *s, uint32_t revision)
{
    char sent[160] = "", latest[160];
    uint32_t configured_epoch = 0;
    unsigned sent_request = 0;
    bool online = false;
    TickType_t retry = 0;
    bool waiting_retry = false;
    bool force_publish = false;
#ifdef MQTT_RESOURCE_DIAGNOSTICS
    TickType_t last_sample = xTaskGetTickCount();
#endif
    while (active(revision))
    {
        taskENTER_CRITICAL();
        const uint32_t epoch = generation;
        const bool connected = s->connected;
#ifdef MQTT_RESOURCE_DIAGNOSTICS
        const unsigned sdk_hwm = s->sdk_hwm;
#endif
        taskEXIT_CRITICAL();
#ifdef MQTT_RESOURCE_DIAGNOSTICS
        const TickType_t now = xTaskGetTickCount();
        if ((TickType_t)(now - last_sample) >= pdMS_TO_TICKS(10000))
        {
            last_sample = now;
            log_resources("running", uxTaskGetStackHighWaterMark(NULL), sdk_hwm);
        }
#endif
        if (!connected)
        {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (configured_epoch != epoch)
        {
            if (!subscribe(client, s, 0, s->topic_set, epoch, revision) ||
                !subscribe(client, s, 1, s->topic_get, epoch, revision))
            {
                if (session_current(s, epoch))
                {
                    set_current_status(revision, "ERROR", "service");
                    return;
                }
                continue;
            }
            configured_epoch = epoch;
            sent[0] = 0;
            online = waiting_retry = false;
        }
        bool get_command = false;
        taskENTER_CRITICAL();
        const bool ready = s->ready;
        const int length = s->used;
        const uint32_t command_generation = s->command_generation;
        if (ready)
        {
            get_command = s->get;
            s->get = false;
            s->reading = true;
            s->ready = false;
        }
        const unsigned request = s->request;
        taskEXIT_CRITICAL();
        if (ready)
        {
            led_control_t control;
            bool accepted = false;
            if (get_command)
                accepted = mqtt_rocket_get_request(s->input, (size_t)length);
            else if (s->rocket ? mqtt_rocket_parse(s->input, (size_t)length, &control)
                               : mqtt_control_parse(s->input, length, &control))
                accepted = led_animator_apply_control(&control, &generation, command_generation);
            /* A valid /get or an accepted /set publishes even when nothing
             * changed, as the cloud expects a fresh snapshot either way. */
            if (accepted)
                ESP_LOGI(MQTT_TAG, "%s applied: %.*s",
                         get_command ? "/get" : "/set", length, s->input);
            else if (!get_command)
                ESP_LOGW(MQTT_TAG, "command rejected: %.*s", length, s->input);
            if (accepted)
                force_publish = true;
            taskENTER_CRITICAL();
            s->reading = false;
            taskEXIT_CRITICAL();
        }
        if (waiting_retry && (TickType_t)(xTaskGetTickCount() - retry) < pdMS_TO_TICKS(1000))
        {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        waiting_retry = false;
        led_control_t snapshot;
        if (active(revision) && session_current(s, epoch) && led_animator_applied_control(&snapshot) &&
            (s->rocket ? mqtt_rocket_format(&snapshot, latest, sizeof(latest))
                       : mqtt_control_format(&snapshot, latest, sizeof(latest))))
        {
            if (force_publish || strcmp(sent, latest) || sent_request != request)
            {
                if (esp_mqtt_client_publish(client, s->topic_state, latest, 0, 0, 1) >= 0)
                {
                    strcpy(sent, latest);
                    sent_request = request;
                    waiting_retry = false;
                    force_publish = false;
                }
                else
                    waiting_retry = true;
            }
            if (!online && active(revision) && session_current(s, epoch))
            {
                online = esp_mqtt_client_publish(client, s->topic_available, "online", 0, 0, 1) >= 0;
                waiting_retry |= !online;
                if (online && session_current(s, epoch))
                    set_current_status(revision, "CONNECTED", "");
            }
            if (waiting_retry)
                retry = xTaskGetTickCount();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void connect_once(uint32_t revision)
{
    mqtt_settings_t *cfg = calloc(1, sizeof(*cfg));
    session_t *s = calloc(1, sizeof(*s));
    esp_mqtt_client_handle_t client = NULL;
    char device[24], client_id[24], base[130];
    if (!cfg || !s || mqtt_settings_read(cfg) != ESP_OK || !cfg->enabled ||
        !mqtt_service_device_id(device))
        goto done;
    s->rocket = cfg->profile == MQTT_PROFILE_ROCKET;
    s->revision = revision;
    snprintf(client_id, sizeof(client_id), "mclighting%s", device + 11);
    if (s->rocket)
        snprintf(base, sizeof(base), "generic/%s", device);
    else if (cfg->base_topic[0])
        strcpy(base, cfg->base_topic);
    else
        snprintf(base, sizeof(base), "mclighting/v1/%s", device);
    snprintf(s->topic_set, sizeof(s->topic_set), "%s/set", base);
    snprintf(s->topic_get, sizeof(s->topic_get), "%s/get", base);
    snprintf(s->topic_state, sizeof(s->topic_state), "%s%s", base, s->rocket ? "" : "/state");
    snprintf(s->topic_available, sizeof(s->topic_available), "%s/availability", base);
    const mqtt_credentials_t *credentials = &cfg->credentials;
    const esp_mqtt_client_config_t options = {
        .host = s->rocket ? "mq.rocket-home.ru" : cfg->host,
        .port = s->rocket ? 1883 : cfg->port,
        .username = credentials->username[0] ? credentials->username : NULL,
        .password = credentials->password[0] ? credentials->password : NULL,
        .client_id = cfg->client_id[0] ? cfg->client_id : client_id,
        .lwt_topic = s->topic_available,
        .lwt_msg = "offline",
        .lwt_retain = 1,
        .transport = MQTT_TRANSPORT_OVER_TCP,
        .protocol_ver = MQTT_PROTOCOL_V_3_1_1,
        .event_handle = event_callback,
        .user_context = s,
    };
    client = esp_mqtt_client_init(&options);
    free(cfg);
    cfg = NULL;
    if (!active(revision))
        goto done;
    set_current_status(revision, "CONNECTING", "");
    if (!client || esp_mqtt_client_start(client) != ESP_OK)
    {
        set_current_status(revision, "ERROR", "service");
        goto done;
    }
    serve(client, s, revision);
    taskENTER_CRITICAL();
    const bool connected = s->connected;
    ++generation;
    taskEXIT_CRITICAL();
    if (connected)
        (void)esp_mqtt_client_publish(client, s->topic_available, "offline", 0, 0, 1);
done:
    if (client)
        esp_mqtt_client_destroy(client);
    else if (active(revision))
        set_current_status(revision, "ERROR", "service");
    free(cfg);
    free(s);
}

static void supervise(void *arg)
{
    (void)arg;
    for (;;)
    {
        taskENTER_CRITICAL();
        const bool run = enabled && !stop_supervisor;
        const uint32_t revision = config_revision;
        taskEXIT_CRITICAL();
        if (!run)
            break;
        if (active(revision))
            connect_once(revision);
        else
            set_current_status(revision, "WAIT_WIFI", "");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    taskENTER_CRITICAL();
    finished = true;
    taskEXIT_CRITICAL();
    for (;;)
        vTaskSuspend(NULL);
}

void mqtt_service_reconcile(void)
{
    taskENTER_CRITICAL();
    const bool run = enabled;
    const bool reap = finished;
    taskEXIT_CRITICAL();
    if (reap && supervisor)
    {
        vTaskDelete(supervisor);
        supervisor = NULL;
        taskENTER_CRITICAL();
        finished = stop_supervisor = false;
        taskEXIT_CRITICAL();
#ifdef MQTT_RESOURCE_DIAGNOSTICS
        log_resources("stopped", 0, 0);
#endif
    }
    if (run && !supervisor && xTaskCreate(supervise, "mqtt_ctl", SUPERVISOR_STACK, NULL, tskIDLE_PRIORITY + 1, &supervisor) != pdPASS)
        set_status("ERROR");
}
