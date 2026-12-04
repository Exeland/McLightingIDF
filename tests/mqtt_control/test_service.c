#include <assert.h>
#include <stdio.h>
#include "../../user_components/mqtt_control/mqtt_service.c"

static TickType_t ticks;
static bool consume_once;
static unsigned applied;
static bool retry_case;
static unsigned state_calls, online_calls;
static unsigned task_creations, task_deletions;

void taskENTER_CRITICAL(void) {}
void taskEXIT_CRITICAL(void) {}
TickType_t xTaskGetTickCount(void) { return ticks; }
void vTaskDelay(TickType_t delay) { ticks += delay; }
void vTaskSuspend(void *task) { (void)task; abort(); }
void vTaskDelete(void *task) { assert(task == &task_creations); ++task_deletions; }
int xTaskCreate(void (*entry)(void *), const char *name, unsigned stack,
                void *arg, unsigned prio, void *handle)
{
    (void)entry; (void)name; (void)stack; (void)arg; (void)prio;
    ++task_creations;
    *(TaskHandle_t *)handle = &task_creations;
    return pdPASS;
}
esp_err_t esp_read_mac(uint8_t *mac, int kind)
{
    (void)kind;
    memset(mac, 1, 6);
    return ESP_OK;
}
esp_err_t mqtt_settings_read(mqtt_settings_t *cfg) { memset(cfg, 0, sizeof(*cfg)); return ESP_OK; }
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *cfg) { (void)cfg; return NULL; }
esp_err_t esp_mqtt_client_start(esp_mqtt_client_handle_t client) { (void)client; return ESP_OK; }
esp_err_t esp_mqtt_client_destroy(esp_mqtt_client_handle_t client) { (void)client; return ESP_OK; }
int esp_mqtt_client_publish(esp_mqtt_client_handle_t c, const char *t, const char *data,
                            int len, int qos, int retain)
{
    (void)c; (void)t; (void)len;
    assert(qos == 0 && retain == 1);
    if (retry_case) {
        if (strcmp(data, "online") == 0) {
            assert(state_calls == online_calls + 1);
            if (++online_calls == 1) return -1;
            mqtt_service_configured(false);
        } else if (++state_calls == 1) return -1;
    }
    return 0;
}
static session_t session;
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t client, const char *topic, int qos)
{
    (void)client; (void)topic; (void)qos;
    int id = strcmp(topic, session.topic_set) == 0 ? 9 : 10;
    esp_mqtt_event_t event = {.event_id = MQTT_EVENT_SUBSCRIBED, .user_context = &session, .msg_id = 9};
    event_callback(&event);
    event.msg_id = id;
    event_callback(&event);
    return id;
}
bool led_animator_applied_control(led_control_t *control)
{
    *control = (led_control_t){.mode = 0, .on = true};
    return true;
}
bool led_animator_apply_control(const led_control_t *control, const uint32_t *epoch, uint32_t expected)
{
    assert(control->fields == LED_CONTROL_POWER && !control->on && epoch == &generation);
    if (*epoch != expected) return false;
    ++applied;
    if (consume_once) mqtt_service_configured(false);
    return true;
}

int main(void)
{
    mqtt_service_configured(true);
    mqtt_service_sta_ready();
    session.revision = config_revision;
    strcpy(session.topic_get, "light/get");
    strcpy(session.topic_set, "light/set");
    esp_mqtt_event_t ev = {.event_id = MQTT_EVENT_CONNECTED, .user_context = &session};
    assert(event_callback(&ev) == ESP_OK && session.connected);
    ev.event_id = MQTT_EVENT_DATA;
    ev.topic = session.topic_get;
    ev.topic_len = (int)strlen(ev.topic);
    unsigned request = session.request;
    assert(event_callback(&ev) == ESP_OK && session.request == request + 1);

    char body[] = "{\"state\":\"OFF\"}";
    ev.topic = session.topic_set;
    ev.topic_len = (int)strlen(ev.topic);
    ev.total_data_len = (int)strlen(body);
    ev.data_len = 4;
    ev.data = body;
    assert(event_callback(&ev) == ESP_OK && session.assembling);
    ev.topic = NULL;
    ev.topic_len = 0;
    ev.current_data_offset = 4;
    ev.data = body + 4;
    ev.data_len = ev.total_data_len - 4;
    assert(event_callback(&ev) == ESP_OK && session.ready);
    ev.topic = session.topic_set;
    ev.topic_len = (int)strlen(ev.topic);
    ev.current_data_offset = 0;
    ev.data = "{}";
    ev.total_data_len = ev.data_len = 2;
    assert(event_callback(&ev) == ESP_OK && session.ready && session.used == (int)strlen(body));
    assert(subscribe(NULL, &session, 0, session.topic_set, generation, config_revision));
    assert(session.ready);
    consume_once = true;
    serve(NULL, &session, config_revision);
    assert(applied == 1 && !enabled);
    mqtt_service_configured(true);
    ev.event_id = MQTT_EVENT_CONNECTED;
    assert(event_callback(&ev) == ESP_OK && !session.ready);
    session.revision = config_revision;
    assert(event_callback(&ev) == ESP_OK);
    retry_case = true;
    serve(NULL, &session, config_revision);
    assert(state_calls == 2 && online_calls == 2);

    mqtt_service_configured(true);
    mqtt_service_reconcile();
    assert(task_creations == 1 && task_deletions == 0);
    mqtt_service_configured(false);
    mqtt_service_configured(true);
    mqtt_service_reconcile();
    assert(stop_supervisor && task_creations == 1 && task_deletions == 0);
    finished = true; // Simulate the worker after destroying its client.
    mqtt_service_reconcile();
    assert(!stop_supervisor && task_creations == 2 && task_deletions == 1);
    puts("PASS MQTT service callbacks, fragments, mailbox, early SUBACK, stale generation and publication retry");
}
