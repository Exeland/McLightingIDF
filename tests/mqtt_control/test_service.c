#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../user_components/WS2812FX-idf/ws2812fx_modes.h"
#include "../../user_components/mqtt_control/mqtt_service.c"

static TickType_t ticks;
static TickType_t tick_limit; /* serve() must not loop forever in HOST tests */
static unsigned delay_calls, delay_hook_at; /* inject traffic mid-serve() */
static void (*delay_hook)(void);
static bool consume_once;
static unsigned applied;
static bool retry_case;
static unsigned state_calls, online_calls;
static unsigned task_creations, task_deletions;
static led_control_t last_applied;
static char state_log[12][160];
static unsigned state_log_count, online_publishes;
static session_t *subscribing;

void taskENTER_CRITICAL(void) {}
void taskEXIT_CRITICAL(void) {}
TickType_t xTaskGetTickCount(void) { return ticks; }
void vTaskDelay(TickType_t delay)
{
    ticks += delay;
    ++delay_calls;
    if (delay_hook_at && delay_calls >= delay_hook_at)
    {
        delay_hook_at = 0;
        delay_hook();
    }
    if (tick_limit && ticks >= tick_limit)
    {
        tick_limit = 0;
        mqtt_service_configured(false);
    }
}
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
    (void)c; (void)t;
    assert(qos == 0 && retain == 1);
    if (len <= 0 && data)
        len = (int)strlen(data); /* the SDK derives the length for zero */
    if (strcmp(data, "online") == 0)
    {
        if (retry_case) {
            assert(state_calls == online_calls + 1);
            if (++online_calls == 1) return -1;
            mqtt_service_configured(false);
        } else
            ++online_publishes;
        return 0;
    }
    if (retry_case && ++state_calls == 1)
        return -1;
    if (state_log_count < sizeof(state_log) / sizeof(*state_log))
        snprintf(state_log[state_log_count], sizeof(*state_log), "%.*s", len, data);
    ++state_log_count;
    return 0;
}
static session_t session, rocket;
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t client, const char *topic, int qos)
{
    (void)client; (void)qos;
    assert(subscribing);
    int id = strcmp(topic, subscribing->topic_set) == 0 ? 9 : 10;
    esp_mqtt_event_t event = {.event_id = MQTT_EVENT_SUBSCRIBED, .user_context = subscribing, .msg_id = 9};
    event_callback(&event);
    event.msg_id = id;
    event_callback(&event);
    return id;
}
static led_control_t snapshot_state = {.mode = 0, .on = true};
bool led_animator_applied_control(led_control_t *control)
{
    *control = snapshot_state;
    return true;
}
bool led_animator_apply_control(const led_control_t *control, const uint32_t *epoch, uint32_t expected)
{
    assert(epoch == &generation);
    if (*epoch != expected) return false;
    last_applied = *control;
    /* Mirror the animator: partial commands merge into the applied state. */
    if (control->fields & LED_CONTROL_MODE) snapshot_state.mode = control->mode;
    if (control->fields & LED_CONTROL_BRIGHTNESS) snapshot_state.brightness = control->brightness;
    if (control->fields & LED_CONTROL_COLOR) snapshot_state.color = control->color;
    if (control->fields & LED_CONTROL_SPEED) snapshot_state.speed = control->speed;
    if (control->fields & LED_CONTROL_POWER) snapshot_state.on = control->on;
    snapshot_state.fields = 31;
    ++applied;
    if (consume_once) mqtt_service_configured(false);
    return true;
}

static void send_data(esp_mqtt_event_t *ev, char *topic, char *body, int length)
{
    ev->topic = topic;
    ev->topic_len = topic ? (int)strlen(topic) : 0;
    ev->current_data_offset = 0;
    ev->total_data_len = length;
    ev->data_len = length;
    ev->data = body;
    assert(event_callback(ev) == ESP_OK);
}

/* Injects a Rocket /get into the mailbox from inside the serve() loop. */
static void inject_get(void)
{
    char body[] = "{}";
    esp_mqtt_event_t get = {.event_id = MQTT_EVENT_DATA, .user_context = &rocket,
                            .topic = rocket.topic_get,
                            .topic_len = (int)strlen(rocket.topic_get),
                            .current_data_offset = 0, .total_data_len = 2,
                            .data_len = 2, .data = body};
    assert(event_callback(&get) == ESP_OK && rocket.ready && rocket.get);
}

/* Runs one serve() pass for the rocket session within a tick budget and
 * re-arms the service for the next scenario. */
static void serve_rocket(void)
{
    tick_limit = ticks + 1000;
    serve(NULL, &rocket, config_revision);
    assert(!enabled && !tick_limit);
    mqtt_service_configured(true);
    rocket.revision = config_revision;
    subscribing = &rocket;
}

int main(void)
{
    subscribing = &session;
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
    /* The custom profile keeps its zero-length-only /get contract: a payload
     * on the get topic is neither assembled nor acknowledged. */
    send_data(&ev, session.topic_get, "{}", 2);
    assert(!session.assembling && !session.ready && session.request == request + 1);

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
    assert(last_applied.fields == LED_CONTROL_POWER && !last_applied.on);
    consume_once = false;
    mqtt_service_configured(true);
    ev.event_id = MQTT_EVENT_CONNECTED;
    assert(event_callback(&ev) == ESP_OK && !session.ready);
    session.revision = config_revision;
    assert(event_callback(&ev) == ESP_OK);
    retry_case = true;
    serve(NULL, &session, config_revision);
    assert(state_calls == 2 && online_calls == 2); /* state first, then online */
    retry_case = false;
    subscribing = &session;

    /* ---- Rocket profile ---- */
    mqtt_service_configured(true);
    mqtt_service_sta_ready();
    snapshot_state = (led_control_t){.mode = 0, .on = true};
    state_log_count = online_publishes = 0;
    memset(&rocket, 0, sizeof(rocket));
    rocket.rocket = true;
    rocket.revision = config_revision;
    strcpy(rocket.topic_set, "generic/x/set");
    strcpy(rocket.topic_get, "generic/x/get");
    strcpy(rocket.topic_state, "generic/x");
    subscribing = &rocket;
    ev.event_id = MQTT_EVENT_CONNECTED;
    ev.user_context = &rocket;
    assert(event_callback(&ev) == ESP_OK && rocket.connected);
    ev.event_id = MQTT_EVENT_DATA;

    /* /get with the empty JSON object the cloud actually sends: the fresh
     * snapshot is published first, availability follows. */
    send_data(&ev, rocket.topic_get, "{}", 2);
    assert(rocket.ready && rocket.get && !rocket.assembling);
    serve_rocket();
    assert(state_log_count == 1 && online_publishes == 1);
    assert(strcmp(state_log[0], "{\"state\":\"ON\",\"brightness\":0,"
                 "\"color\":{\"r\":0,\"g\":0,\"b\":0},\"program\":\"one\","
                 "\"work_speed\":\"min\"}") == 0);

    /* /set brightness: percent command converts to the internal scale and
     * forces a snapshot publication. */
    unsigned applied_before = applied;
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_set, "{\"brightness\":50}", 17);
    assert(rocket.ready && !rocket.get && !rocket.assembling);
    serve_rocket();
    assert(applied == applied_before + 1);
    assert(last_applied.fields == LED_CONTROL_BRIGHTNESS && last_applied.brightness == 128);
    assert(state_log_count == 1 && strstr(state_log[0], "\"brightness\":50"));

    /* A repeated identical command still applies and still publishes. */
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_set, "{\"brightness\":50}", 17);
    assert(rocket.ready);
    serve_rocket();
    assert(applied == applied_before + 2 && state_log_count == 1);

    /* /set work_speed maps the cloud level to the internal speed scale. */
    applied_before = applied;
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_set, "{\"work_speed\":\"fast\"}", 21);
    assert(rocket.ready && !rocket.get);
    serve_rocket();
    assert(applied == applied_before + 1);
    assert(last_applied.fields == LED_CONTROL_SPEED && last_applied.speed == 153);
    assert(state_log_count == 1 && strstr(state_log[0], "\"work_speed\":\"fast\""));

    /* Invalid commands are rejected: nothing is applied and the forced
     * publication does not happen (the baseline snapshot a fresh serve()
     * call republishes still reflects the previous accepted state). */
    applied_before = applied;
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_set, "{\"speed\":256}", 13);
    assert(rocket.ready);
    serve_rocket();
    assert(applied == applied_before);
    assert(state_log_count == 1 && last_applied.fields == LED_CONTROL_SPEED);

    /* A whitespace-only /get object publishes; a malformed one does not
     * force anything beyond the fresh-serve baseline snapshot. */
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_get, "{ }", 3);
    assert(rocket.ready && rocket.get);
    serve_rocket();
    assert(state_log_count == 1);
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_get, "{a}", 3);
    assert(rocket.ready && rocket.get);
    serve_rocket();
    assert(state_log_count == 1); /* only the fresh-serve baseline snapshot */

    /* The empty-payload /get request still works. */
    state_log_count = online_publishes = 0;
    request = rocket.request;
    send_data(&ev, rocket.topic_get, NULL, 0);
    assert(rocket.request == request + 1 && !rocket.ready);
    serve_rocket();
    assert(state_log_count == 1);

    /* A /get arriving mid-session forces a publication even though the
     * snapshot is unchanged and was already published. */
    state_log_count = online_publishes = 0;
    delay_calls = 0;
    delay_hook_at = 2;
    delay_hook = inject_get;
    serve_rocket();
    delay_hook = NULL;
    assert(state_log_count == 2); /* baseline snapshot + forced repeat */
    assert(online_publishes == 1); /* availability stays single */

    /* An effect outside the program table omits the program field only. */
    snapshot_state.mode = FX_MODE_SPARKLE;
    state_log_count = online_publishes = 0;
    send_data(&ev, rocket.topic_get, "{}", 2);
    assert(rocket.ready);
    serve_rocket();
    assert(state_log_count == 1);
    assert(strcmp(state_log[0], "{\"state\":\"ON\",\"brightness\":50,"
                 "\"color\":{\"r\":0,\"g\":0,\"b\":0},\"work_speed\":\"fast\"}") == 0);
    snapshot_state = (led_control_t){.mode = 0, .on = true};
    subscribing = &session;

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
    puts("PASS MQTT service: callbacks, fragments, mailbox, early SUBACK, stale generation, "
         "publication retry, Rocket /get and /set handling");
}
