/*
 * @FilePath: wifi_manager.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"

#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_event_loop.h"
#include "esp_log.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"

#include "../settings/settings.h"
#include "../http_app/http_app.h"
#include "../dns_server/dns_server.h"
#include "wifi_manager.h"
#include "../../main/memory_diagnostics.h"
#include "../mqtt_control/mqtt_service.h"

/* Configuration */
#define WM_QUEUE_LENGTH 8U
#define WM_TASK_STACK 4096U
#define WM_POLL_MS 100U
#define WM_BACKGROUND_MS 30000U
#define WM_CONNECT_TIMEOUT_MS 30000U
#define WM_SCAN_TIMEOUT_MS 30000U
#define WM_SERVICE_RETRY_MS 1000U
#define WM_DESTROY_WAIT_MS 5000U

/* Types */
typedef void (*wm_callback_t)(void *);

typedef enum
{
  WM_LIFE_NEW,
  WM_LIFE_CREATING,
  WM_LIFE_IDLE,
  WM_LIFE_STARTING,
  WM_LIFE_RUNNING,
  WM_LIFE_STOPPING,
  WM_LIFE_FAILED
} wm_lifecycle_t;

typedef enum
{
  WM_LINK_NONE,
  WM_LINK_DOWN,
  WM_LINK_UP
} wm_link_event_t;

typedef enum
{
  WM_SERVICE_NONE,
  WM_SERVICE_AP,
  WM_SERVICE_STA
} wm_service_t;

typedef struct
{
  wm_link_event_t link;
  system_event_sta_disconnected_t disconnected;
  system_event_sta_got_ip_t got_ip;
  bool ap_changed;
  bool ap_started;
  bool scan_done;
  bool ip_lost;
} wm_pending_t;

/* Constants. Preserve existing external symbols and bit values. */
static const char TAG[] = "wifi_manager";

const int WIFI_MANAGER_WIFI_CONNECTED_BIT = BIT0;
const int WIFI_MANAGER_AP_STA_CONNECTED_BIT = BIT1;
const int WIFI_MANAGER_AP_STARTED_BIT = BIT2;
const int WIFI_MANAGER_REQUEST_STA_CONNECT_BIT = BIT3;
const int WIFI_MANAGER_STA_DISCONNECT_BIT = BIT4;
const int WIFI_MANAGER_REQUEST_RESTORE_STA_BIT = BIT5;
const int WIFI_MANAGER_REQUEST_WIFI_DISCONNECT_BIT = BIT6;
const int WIFI_MANAGER_SCAN_BIT = BIT7;
const int WIFI_MANAGER_REQUEST_DISCONNECT_BIT = BIT8;

/* Module state. SDK event loop and RTOS objects live until reboot.
 * Only the manager task changes Wi-Fi mode and starts/stops HTTP/DNS.
 * Event/timer callbacks never wait for the manager queue. */
static EventGroupHandle_t wifi_manager_event_group = NULL;
TimerHandle_t wifi_manager_retry_timer = NULL;
TimerHandle_t wifi_manager_shutdown_ap_timer = NULL;
SemaphoreHandle_t wifi_manager_sta_ip_mutex = NULL;
QueueHandle_t wifi_manager_queue = NULL;

static TaskHandle_t task_wifi_manager = NULL;
static wifi_config_t sta_config;
static char sta_ip_buffer[IP4ADDR_STRLEN_MAX] = "0.0.0.0";
static wm_callback_t callbacks[WM_MESSAGE_CODE_COUNT];

char *wifi_manager_sta_ip = sta_ip_buffer;
wifi_config_t *wifi_config = &sta_config; /* STA only: wifi_config_t is a union. */
void (**cb_ptr_arr)(void *) = callbacks;

static wm_lifecycle_t lifecycle = WM_LIFE_NEW;
static bool run_requested;
static bool accept_events;
static wm_pending_t pending;
static bool stack_initialized;

/* Manager-task-only state. */
static bool ap_started;
static bool sta_allowed;
static bool connecting;
static bool retry_pending;
static bool shutdown_pending;
static bool scan_pending;
static bool scan_cancel_pending;
static bool service_dirty;
static bool sta_ip_dirty;
static bool ap_fallback_pending;
static bool dns_running;
static bool http_running;
static bool http_stop_pending;
static bool recovering_sta;
static TickType_t background_started;
static wm_service_t service_mode;
static uint32_t service_ip;
static uint32_t sta_ip;
static unsigned int retries;
static intptr_t retry_reason;
static TickType_t retry_started;
static TickType_t scan_started;
static TickType_t shutdown_started;
static TickType_t connect_started;
static TickType_t service_attempt;
static wifi_mode_t current_mode;

/* Cross-module API supplied by the accompanying http_app.c.
 * These are task-context APIs; never call from an HTTP handler. */
extern esp_err_t http_app_stop_sync(void);
extern esp_err_t http_app_start_checked(bool lru_purge_enable, char *root_ip);

/* Private declarations */
static esp_err_t event_handler(void *ctx, system_event_t *event);
static void wm_wake(void);
static void wm_start_ap(void);
static void wm_connect(intptr_t reason);
static void wm_link_down(system_event_sta_disconnected_t *event);
static void wm_link_up(system_event_sta_got_ip_t *event);
static void wm_dispatch(const queue_message *msg);
static void wm_reconcile_services(void);

/* Helpers */
static TickType_t wm_ticks(uint32_t ms)
{
  TickType_t ticks = pdMS_TO_TICKS(ms);
  return ticks != 0 ? ticks : 1;
}

static bool wm_elapsed(TickType_t start, uint32_t ms)
{
  return (TickType_t)(xTaskGetTickCount() - start) >= wm_ticks(ms);
}

static bool wm_ok(const char *operation, esp_err_t err)
{
  if (err == ESP_OK)
    return true;
  ESP_LOGE(TAG, "%s: %s (%d)", operation, esp_err_to_name(err), (int)err);
  return false;
}

static void wm_callback(message_code_t code, void *param)
{
  wm_callback_t callback = NULL;
  if ((unsigned int)code >= WM_MESSAGE_CODE_COUNT)
    return;
  taskENTER_CRITICAL();
  if (cb_ptr_arr != NULL)
    callback = cb_ptr_arr[code];
  taskEXIT_CRITICAL();
  if (callback != NULL)
    callback(param);
}

static void wm_wake(void)
{
  /* A full queue already guarantees that the task will wake. The mailbox
   * is independent of the queue, so internal state cannot be lost. */
  queue_message msg = {.code = WM_MESSAGE_CODE_COUNT, .param = NULL};
  if (wifi_manager_queue != NULL)
    (void)xQueueSend(wifi_manager_queue, &msg, 0);
}

/* Timer callbacks are one-shot and only wake the manager. The manager
 * checks its own deadlines, including when a timer command cannot be queued. */
void wifi_manager_timer_retry_cb(TimerHandle_t xTimer)
{
  (void)xTimer;
  wm_wake();
}

void wifi_manager_timer_shutdown_ap_cb(TimerHandle_t xTimer)
{
  (void)xTimer;
  wm_wake();
}

static void wm_cancel_timer(TimerHandle_t timer)
{
  if (timer != NULL && xTimerStop(timer, 0) != pdPASS)
    ESP_LOGW(TAG, "Timer stop command not queued; deadline disabled");
}

static void wm_arm_timer(TimerHandle_t timer, uint32_t ms)
{
  if (timer != NULL && ms != 0 &&
      xTimerChangePeriod(timer, wm_ticks(ms), 0) != pdPASS)
    ESP_LOGW(TAG, "Timer command not queued; polling deadline instead");
}

/* Coalesce only state notifications, not application commands.
 * The latest link state wins if multiple SDK events arrive before processing.
 * No malloc, no blocking queue send, no calls into HTTP/DNS here. */
static esp_err_t event_handler(void *ctx, system_event_t *event)
{
  bool wake = false;
  (void)ctx;
  if (event == NULL)
    return ESP_ERR_INVALID_ARG;

  if (event->event_id == SYSTEM_EVENT_STA_LOST_IP || event->event_id == SYSTEM_EVENT_STA_DISCONNECTED)
    mqtt_service_sta_lost();

  taskENTER_CRITICAL();
  if (accept_events)
  {
    switch (event->event_id)
    {
    case SYSTEM_EVENT_STA_GOT_IP:
      pending.got_ip = event->event_info.got_ip;
      pending.link = WM_LINK_UP;
      pending.ip_lost = false;
      wake = true;
      break;
    case SYSTEM_EVENT_STA_DISCONNECTED:
      pending.disconnected = event->event_info.disconnected;
      pending.link = WM_LINK_DOWN;
      pending.ip_lost = false;
      wake = true;
      break;
    case SYSTEM_EVENT_STA_LOST_IP:
      pending.ip_lost = true;
      wake = true;
      break;
    case SYSTEM_EVENT_AP_START:
    case SYSTEM_EVENT_AP_STOP:
      pending.ap_changed = true;
      pending.ap_started = event->event_id == SYSTEM_EVENT_AP_START;
      wake = true;
      break;
    case SYSTEM_EVENT_SCAN_DONE:
      pending.scan_done = true;
      wake = true;
      break;
    case SYSTEM_EVENT_AP_STAIPASSIGNED:
    case SYSTEM_EVENT_AP_STACONNECTED:
    case SYSTEM_EVENT_AP_STADISCONNECTED:
      /* Services belong to the network, not an individual AP client. */
      break;
    default:
      break;
    }
  }
  taskEXIT_CRITICAL();
  if (wake)
    wm_wake();
  return ESP_OK;
}

/* Settings must expose character arrays (not pointers). Accept exact-width
 * SSIDs and 64-hex STA PSKs; otherwise require NUL termination.
 * Reject rather than truncate credentials or silently downgrade security. */
static bool wm_copy_ssid(uint8_t *dst, size_t capacity, const char *src,
                         size_t src_capacity, size_t *length)
{
  size_t n;
  if (src == NULL)
    return false;
  for (n = 0; n < src_capacity && n <= capacity && src[n] != '\0'; ++n)
    ;
  if (n == 0 || n > capacity || (n == src_capacity && n != capacity))
    return false;
  memset(dst, 0, capacity);
  memcpy(dst, src, n);
  *length = n;
  return true;
}

static bool wm_copy_password(uint8_t *dst, size_t capacity, const char *src,
                             size_t src_capacity, bool allow_raw_psk,
                             bool *open)
{
  size_t n;
  if (src == NULL)
    return false;
  for (n = 0; n < src_capacity && n <= capacity && src[n] != '\0'; ++n)
    ;
  if (n > capacity || (n == src_capacity && n != capacity))
    return false;
  if (n != 0 && n < WPA2_MINIMUM_PASSWORD_LENGTH)
    return false;
  if (n == capacity)
  {
    if (!allow_raw_psk || n != 64U)
      return false;
    for (size_t i = 0; i < n; ++i)
    {
      char c = src[i];
      if (!((c >= '0' && c <= '9') ||
            (c >= 'a' && c <= 'f') ||
            (c >= 'A' && c <= 'F')))
        return false;
    }
  }
  memset(dst, 0, capacity);
  memcpy(dst, src, n);
  *open = n == 0;
  return true;
}

/* Settings persistence belongs to the settings component; no fake save. */
esp_err_t wifi_manager_save_sta_config(void)
{
  return ESP_ERR_NOT_SUPPORTED;
}

static bool wm_read_sta(wifi_config_t *out)
{
  t_settings snapshot;
  const t_settings *sett = settings_snapshot(&snapshot) ? &snapshot : NULL;
  wifi_config_t cfg = {0};
  size_t ssid_len;
  bool open;

  if (sett == NULL || !sett->nw_enable ||
      !wm_copy_ssid(cfg.sta.ssid, sizeof(cfg.sta.ssid),
                    (const char *)sett->nw.ssid, sizeof(sett->nw.ssid),
                    &ssid_len) ||
      !wm_copy_password(cfg.sta.password, sizeof(cfg.sta.password),
                        (const char *)sett->nw.pswd, sizeof(sett->nw.pswd),
                        true, &open))
  {
    ESP_LOGW(TAG, "STA settings disabled or invalid");
    return false;
  }

  cfg.sta.threshold.authmode = open ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
  *out = cfg;
  return true;
}

bool wifi_manager_fetch_wifi_sta_config(void)
{
  wifi_config_t cfg;
  if (!wm_read_sta(&cfg))
    return false;
  taskENTER_CRITICAL();
  sta_config = cfg;
  taskEXIT_CRITICAL();
  ESP_LOGI(TAG, "STA configuration loaded");
  return true;
}

bool wifi_manager_lock_sta_ip_string(TickType_t xTicksToWait)
{
  return wifi_manager_sta_ip_mutex != NULL &&
         xSemaphoreTake(wifi_manager_sta_ip_mutex, xTicksToWait) == pdTRUE;
}

void wifi_manager_unlock_sta_ip_string(void)
{
  if (wifi_manager_sta_ip_mutex != NULL)
    (void)xSemaphoreGive(wifi_manager_sta_ip_mutex);
}

static bool wm_try_update_sta_ip_string(uint32_t ip)
{
  ip4_addr_t ip4;
  ip4.addr = ip;
  if (!wifi_manager_lock_sta_ip_string(wm_ticks(WM_SERVICE_RETRY_MS)))
    return false;
  if (ip4addr_ntoa_r(&ip4, sta_ip_buffer, sizeof(sta_ip_buffer)) == NULL)
    memcpy(sta_ip_buffer, "0.0.0.0", sizeof("0.0.0.0"));
  wifi_manager_unlock_sta_ip_string();
  return true;
}

void wifi_manager_safe_update_sta_ip_string(uint32_t ip)
{
  if (!wm_try_update_sta_ip_string(ip))
    ESP_LOGW(TAG, "STA IP mutex unavailable");
}

/* Caller must hold the STA IP mutex when reading this pointer. */
char *wifi_manager_get_sta_ip_string(void)
{
  return wifi_manager_sta_ip;
}

void wifi_manager_get_esp_ip_info_ap(tcpip_adapter_ip_info_t *ip)
{
  if (ip != NULL && !wm_ok("AP IP info",
                           tcpip_adapter_get_ip_info(TCPIP_ADAPTER_IF_AP, ip)))
    memset(ip, 0, sizeof(*ip));
}

void wifi_manager_get_esp_ip_info_sta(tcpip_adapter_ip_info_t *ip)
{
  if (ip != NULL && !wm_ok("STA IP info",
                           tcpip_adapter_get_ip_info(TCPIP_ADAPTER_IF_STA, ip)))
    memset(ip, 0, sizeof(*ip));
}

/* Service transitions are serialized with successful synchronous HTTP stop.
 * The AP portal remains available while AP is up, including between clients. */
static void wm_reconcile_services(void)
{
  wm_service_t wanted = sta_ip != 0 ? WM_SERVICE_STA : ap_started ? WM_SERVICE_AP
                                                                  : WM_SERVICE_NONE;
  uint32_t wanted_ip = wanted == WM_SERVICE_STA ? sta_ip : 0;
  bool want_dns = wanted == WM_SERVICE_AP;
  char root[IP4ADDR_STRLEN_MAX];
  ip4_addr_t ip4;

  if (dns_running && !want_dns)
  {
    dns_server_stop();
    dns_running = false;
  }

  if (!http_stop_pending && http_running && service_mode == wanted && service_ip == wanted_ip)
  {
    service_dirty = false;
    return;
  }

  /* Also stop a partially-started HTTP server before retrying. */
  http_stop_pending = true;
  if (!wm_ok("HTTP stop", http_app_stop_sync()))
    return;
  http_stop_pending = false;
  http_running = false;
  service_mode = WM_SERVICE_NONE;
  service_ip = 0;

  if (wanted == WM_SERVICE_NONE)
  {
    service_dirty = false;
    return;
  }

  if (wanted == WM_SERVICE_STA)
  {
    ip4.addr = wanted_ip;
    if (ip4addr_ntoa_r(&ip4, root, sizeof(root)) == NULL)
      return;
  }
  else
  {
    int n = snprintf(root, sizeof(root), "%s", CONFIG_DEFAULT_AP_IP);
    if (n < 0 || (size_t)n >= sizeof(root))
      return;
  }

  /* Reclaim idle HTTP sessions in STA mode too when the socket table fills. */
  if (!wm_ok("HTTP start", http_app_start_checked(true, root)))
    return;

  http_running = true;
  service_mode = wanted;
  service_ip = wanted_ip;
  if (want_dns && !dns_running)
  {
    dns_server_start();
    dns_running = true;
  }
  service_dirty = false;
}

static void wm_mark_services(void)
{
  service_dirty = true;
  service_attempt = xTaskGetTickCount() - wm_ticks(WM_SERVICE_RETRY_MS);
}

static bool wm_set_mode(wifi_mode_t mode)
{
  if (current_mode == mode)
    return true;
  if (!wm_ok("Wi-Fi mode", esp_wifi_set_mode(mode)))
    return false;
  current_mode = mode;
  return true;
}

static void wm_clear_requests(void)
{
  xEventGroupClearBits(wifi_manager_event_group,
                       WIFI_MANAGER_REQUEST_STA_CONNECT_BIT |
                           WIFI_MANAGER_REQUEST_RESTORE_STA_BIT |
                           WIFI_MANAGER_REQUEST_DISCONNECT_BIT);
}

static void wm_stop_retry(void)
{
  retry_pending = false;
  wm_cancel_timer(wifi_manager_retry_timer);
}

static void wm_stop_shutdown(void)
{
  shutdown_pending = false;
  wm_cancel_timer(wifi_manager_shutdown_ap_timer);
}

static void wm_cancel_scan(void)
{
  if (scan_pending && !scan_cancel_pending)
  {
    if (wm_ok("Scan stop", esp_wifi_scan_stop()))
      scan_cancel_pending = true;
  }
}

static void wm_start_ap(void)
{
  recovering_sta = false;
  connecting = false;
  sta_allowed = false;
  wm_stop_retry();
  wm_stop_shutdown();
  wm_cancel_scan();
  wm_clear_requests();
  sta_ip = 0;
  sta_ip_dirty = !wm_try_update_sta_ip_string(0);
  xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_WIFI_CONNECTED_BIT);
  /* Change mode without an unnecessary stop/start cycle. */
  retries = 0;
  retry_started = xTaskGetTickCount();
  ap_fallback_pending = !wm_set_mode(WIFI_MODE_AP);
  wm_mark_services();
}

/* Only the manager task owns recovery. Manual AP never arms it. */
static void wm_auto_ap(const char *reason)
{
  ESP_LOGW(TAG, "Automatic AP: %s", reason);
  wm_start_ap();
  recovering_sta = sta_config.sta.ssid[0] != 0;
  background_started = xTaskGetTickCount();
}

static void wm_schedule_retry(void)
{
  if (recovering_sta || ap_started ||
      retries >= CONFIG_WIFI_MANAGER_MAX_RETRY_START_AP)
  {
    wm_auto_ap(recovering_sta || ap_started ? "STA failed with AP active" : "STA retry limit");
    return;
  }
  ++retries;
  retry_reason = CONNECTION_REQUEST_AUTO_RECONNECT;
  retry_pending = true;
  retry_started = xTaskGetTickCount();
  wm_arm_timer(wifi_manager_retry_timer, CONFIG_WIFI_MANAGER_RETRY_TIMER);
}

static void wm_connect(intptr_t reason)
{
  wifi_config_t cfg;
  if (connecting || sta_ip != 0)
    return;
  ap_fallback_pending = false;
  wm_stop_retry();
  sta_allowed = true;
  wm_clear_requests();
  if (reason == CONNECTION_REQUEST_USER)
  {
    retries = 0;
    xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_REQUEST_STA_CONNECT_BIT);
  }
  else if (reason == CONNECTION_REQUEST_RESTORE_CONNECTION)
  {
    xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_REQUEST_RESTORE_STA_BIT);
  }

  taskENTER_CRITICAL();
  cfg = sta_config;
  taskEXIT_CRITICAL();

  if (cfg.sta.ssid[0] == '\0' ||
      !wm_set_mode(recovering_sta || ap_started || current_mode == WIFI_MODE_AP ? WIFI_MODE_APSTA : WIFI_MODE_STA) ||
      !wm_ok("STA config", esp_wifi_set_config(WIFI_IF_STA, &cfg)))
  {
    wm_auto_ap("STA configuration failed");
    return;
  }

  /* Do not overlap an explicit scan and a connection request. */
  if (scan_pending)
  {
    wm_cancel_scan();
    retry_reason = reason;
    retry_pending = true;
    retry_started = xTaskGetTickCount();
    wm_arm_timer(wifi_manager_retry_timer, CONFIG_WIFI_MANAGER_RETRY_TIMER);
    return;
  }

  if (!wm_ok("STA connect", esp_wifi_connect()))
  {
    if (reason == CONNECTION_REQUEST_USER)
      wm_auto_ap("STA connect failed");
    else
      wm_schedule_retry();
    return;
  }
  connecting = true;
  connect_started = xTaskGetTickCount();
}

static void wm_link_down(system_event_sta_disconnected_t *event)
{
  EventBits_t bits = xEventGroupGetBits(wifi_manager_event_group);
  /* A delayed disconnect may arrive before a failed AP mode change is
   * retried. Preserve the manual/automatic choice made by wm_start_ap. */
  if (!sta_allowed)
  {
    wm_callback(WM_EVENT_STA_DISCONNECTED, event);
    return;
  }
  ESP_LOGI(TAG, "STA disconnected (reason %u)", (unsigned int)event->reason);
  connecting = false;
  sta_ip = 0;
  sta_ip_dirty = !wm_try_update_sta_ip_string(0);
  xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_WIFI_CONNECTED_BIT);
  wm_stop_shutdown();
  wm_clear_requests();
  wm_mark_services();

  if (bits & WIFI_MANAGER_REQUEST_STA_CONNECT_BIT)
    wm_auto_ap("STA request disconnected");
  else
  {
    wm_stop_retry();
    wm_schedule_retry();
  }
  wm_callback(WM_EVENT_STA_DISCONNECTED, event);
}

static void wm_link_up(system_event_sta_got_ip_t *event)
{
  if (!sta_allowed ||
      current_mode == WIFI_MODE_AP || event->ip_info.ip.addr == 0)
    return;
  ESP_LOGI(TAG, "sta ip: " IPSTR ", mask: " IPSTR ", gw: " IPSTR,
           IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.netmask),
           IP2STR(&event->ip_info.gw));
  connecting = false;
  retries = 0;
  wm_stop_retry();
  wm_clear_requests();
  if (recovering_sta)
    ESP_LOGI(TAG, "STA connection restored");
  recovering_sta = false;
  sta_ip = event->ip_info.ip.addr;
  mqtt_service_sta_ready();
  sta_ip_dirty = !wm_try_update_sta_ip_string(sta_ip);
  xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_WIFI_CONNECTED_BIT);
  wm_mark_services();

  if (ap_started || current_mode == WIFI_MODE_APSTA)
  {
    shutdown_pending = true;
    shutdown_started = xTaskGetTickCount();
    wm_arm_timer(wifi_manager_shutdown_ap_timer,
                 CONFIG_WIFI_MANAGER_SHUTDOWN_AP_TIMER);
  }
  wm_callback(WM_EVENT_STA_GOT_IP, event);
}

static void wm_scan_done(void)
{
  wifi_ap_record_t record;
  uint16_t count = 1;

  /* The current application exposes no scan-result list. Release the SDK
   * list by retrieving a bounded number of records. Callbacks are
   * notifications only, as in the original implementation. */
  (void)wm_ok("Scan records", esp_wifi_scan_get_ap_records(&count, &record));
  scan_pending = false;
  scan_cancel_pending = false;
  xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_SCAN_BIT);
  wm_callback(WM_EVENT_SCAN_DONE, NULL);
}

/* Validate before applying queued IP events, including during DHCP.
 * Switching to AP cancels the old association before using new credentials. */
static void wm_check_sta_settings(void)
{
  if (!recovering_sta && !retry_pending && !connecting)
    return;
  wifi_config_t cfg = {0};
  bool valid = wm_read_sta(&cfg);
  taskENTER_CRITICAL();
  bool changed = !valid ||
      memcmp(cfg.sta.ssid, sta_config.sta.ssid, sizeof(cfg.sta.ssid)) ||
      memcmp(cfg.sta.password, sta_config.sta.password, sizeof(cfg.sta.password));
  if (changed)
    sta_config = cfg;
  taskEXIT_CRITICAL();
  if (changed)
  {
    if (valid)
      wm_auto_ap("STA settings changed");
    else
      wm_start_ap();
  }
}

static void wm_process_pending(void)
{
  wm_pending_t events;
  taskENTER_CRITICAL();
  events = pending;
  memset(&pending, 0, sizeof(pending));
  taskEXIT_CRITICAL();

  if (events.ap_changed)
  {
    ap_started = events.ap_started;
    if (ap_started)
      xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_AP_STARTED_BIT);
    else
      xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_AP_STARTED_BIT);
    wm_mark_services();
  }
  if (events.scan_done)
    wm_scan_done();
  if (events.link == WM_LINK_DOWN)
    wm_link_down(&events.disconnected);
  else if (events.link == WM_LINK_UP && !events.ip_lost)
    wm_link_up(&events.got_ip);
  if (events.ip_lost && sta_allowed && current_mode != WIFI_MODE_AP)
  {
    sta_ip = 0;
    sta_ip_dirty = !wm_try_update_sta_ip_string(0);
    xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_WIFI_CONNECTED_BIT);
    wm_stop_shutdown();
    wm_mark_services();
    /* DHCP lost its address. Give DHCP a bounded chance to recover. */
    connecting = true;
    connect_started = xTaskGetTickCount();
  }
}

static void wm_stop_ap(void)
{
  if (sta_ip == 0)
    return;
  if (wm_set_mode(WIFI_MODE_STA))
  {
    wm_stop_shutdown();
    wm_mark_services();
  }
}

static void wm_disconnect(void)
{
  wm_stop_retry();
  wm_stop_shutdown();
  sta_allowed = false;
  xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_REQUEST_DISCONNECT_BIT);
  /* Clear the in-RAM configuration only; persistence belongs to settings. */
  taskENTER_CRITICAL();
  memset(&sta_config, 0, sizeof(sta_config));
  taskEXIT_CRITICAL();
  /* Switching to AP-only terminates the STA operation, even if it is
   * already disconnected. Do not rely on a disconnect event. */
  wm_start_ap();
}

static void wm_dispatch(const queue_message *msg)
{
  bool notify = true;
  switch (msg->code)
  {
  case WM_ORDER_LOAD_AND_RESTORE_STA:
    if (wifi_manager_fetch_wifi_sta_config())
      wm_connect(CONNECTION_REQUEST_RESTORE_CONNECTION);
    else
      wm_start_ap();
    break;
  case WM_ORDER_CONNECT_STA:
    wm_connect((intptr_t)msg->param);
    break;
  case WM_ORDER_DISCONNECT_STA:
    wm_disconnect();
    break;
  case WM_ORDER_START_AP:
    wm_start_ap();
    break;
  case WM_ORDER_STOP_AP:
    wm_stop_ap();
    break;
  case WM_ORDER_START_HTTP_SERVER:
  case WM_ORDER_STOP_HTTP_SERVER:
    /* Legacy notifications: reconcile with actual network availability,
     * never stop a working portal because one AP client left. */
    wm_mark_services();
    break;
  case WM_ORDER_START_WIFI_SCAN:
    if (!scan_pending && !connecting)
    {
      wifi_scan_config_t cfg = {.show_hidden = true};
      if (wm_set_mode(current_mode == WIFI_MODE_AP ? WIFI_MODE_APSTA : current_mode) &&
          wm_ok("Scan start", esp_wifi_scan_start(&cfg, false)))
      {
        scan_pending = true;
        scan_started = xTaskGetTickCount();
        scan_cancel_pending = false;
        xEventGroupSetBits(wifi_manager_event_group, WIFI_MANAGER_SCAN_BIT);
      }
    }
    break;
  case WM_EVENT_SCAN_DONE:
    wm_scan_done();
    notify = false;
    break;
  case WM_EVENT_STA_DISCONNECTED:
    /* Compatibility for external producers of legacy heap-owned events. */
    if (msg->param != NULL)
    {
      wm_link_down(msg->param);
      free(msg->param);
    }
    notify = false;
    break;
  case WM_EVENT_STA_GOT_IP:
    if (msg->param != NULL)
    {
      wm_link_up(msg->param);
      free(msg->param);
    }
    notify = false;
    break;
  default:
    notify = false;
    break;
  }
  if (notify)
    wm_callback(msg->code, NULL);
}

static void wm_process_deadlines(void)
{
  if (sta_ip_dirty)
    sta_ip_dirty = !wm_try_update_sta_ip_string(sta_ip);
  if (connecting && wm_elapsed(connect_started, WM_CONNECT_TIMEOUT_MS))
  {
    ESP_LOGW(TAG, "STA operation timeout");
    connecting = false;
    /* Mode change terminates the outstanding STA attempt. */
    wm_auto_ap("STA/DHCP timeout");
  }
  if (scan_pending && wm_elapsed(scan_started, WM_SCAN_TIMEOUT_MS))
  {
    ESP_LOGW(TAG, "Scan completion timeout");
    wm_cancel_scan();
    /* Do not start a new scan while cancellation is uncertain.
     * A mode change is the fallback to terminate the scan. */
    scan_pending = scan_cancel_pending = false;
    xEventGroupClearBits(wifi_manager_event_group, WIFI_MANAGER_SCAN_BIT);
    if (sta_ip == 0)
    {
      if (recovering_sta || sta_allowed)
        wm_auto_ap("scan timeout");
      else
        wm_start_ap();
    }
  }
  if (recovering_sta && !connecting && !retry_pending && !scan_pending &&
      !ap_fallback_pending && sta_ip == 0 && wm_elapsed(background_started, WM_BACKGROUND_MS))
  {
    background_started = xTaskGetTickCount();
    ESP_LOGI(TAG, "Background STA attempt");
    wm_connect(CONNECTION_REQUEST_AUTO_RECONNECT);
  }
  if (retry_pending && wm_elapsed(retry_started, CONFIG_WIFI_MANAGER_RETRY_TIMER))
  {
    if (scan_pending)
      wm_cancel_scan();
    else
    {
      intptr_t reason = retry_reason;
      wm_stop_retry();
      wm_connect(reason);
    }
  }
  if (shutdown_pending &&
      (CONFIG_WIFI_MANAGER_SHUTDOWN_AP_TIMER == 0 ||
       wm_elapsed(shutdown_started, CONFIG_WIFI_MANAGER_SHUTDOWN_AP_TIMER)))
  {
    shutdown_started = xTaskGetTickCount();
    wm_stop_ap();
  }
  if (ap_fallback_pending && wm_elapsed(retry_started, WM_SERVICE_RETRY_MS))
  {
    retry_started = xTaskGetTickCount();
    ap_fallback_pending = !wm_set_mode(WIFI_MODE_AP);
  }
  if (service_dirty && wm_elapsed(service_attempt, WM_SERVICE_RETRY_MS))
  {
    service_attempt = xTaskGetTickCount();
    wm_reconcile_services();
  }
}

/* Initialization is performed only once. No duplicate TCP/IP initialization. */
static bool wm_init_stack(void)
{
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  esp_err_t err;

  if (stack_initialized)
    return true;
  tcpip_adapter_init();
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    return wm_ok("Default event loop", err);
  if (!wm_ok("Wi-Fi init", esp_wifi_init(&init)) ||
      !wm_ok("Wi-Fi RAM storage", esp_wifi_set_storage(WIFI_STORAGE_RAM)) ||
      !wm_ok("Legacy event loop", esp_event_loop_init(event_handler, NULL)))
    return false;
  stack_initialized = true;
  return true;
}

static bool wm_start_radio(void)
{
  t_settings *settings = settings_get();
  wifi_config_t ap = {0};
  tcpip_adapter_ip_info_t ap_ip = {0};
  size_t ssid_len;
  bool open;
  esp_err_t err;

  if (settings == NULL ||
      !wm_copy_ssid(ap.ap.ssid, sizeof(ap.ap.ssid),
                    (const char *)settings->ap.ssid, sizeof(settings->ap.ssid),
                    &ssid_len) ||
      !wm_copy_password(ap.ap.password, sizeof(ap.ap.password),
                        (const char *)settings->ap.pswd, sizeof(settings->ap.pswd),
                        false, &open))
  {
    ESP_LOGE(TAG, "Invalid AP settings; refusing to start an open fallback");
    return false;
  }

  ap.ap.ssid_len = (uint8_t)ssid_len;
  ap.ap.channel = CONFIG_DEFAULT_AP_CHANNEL;
  ap.ap.ssid_hidden = DEFAULT_AP_SSID_HIDDEN;
  ap.ap.max_connection = CONFIG_DEFAULT_AP_MAX_CONNECTIONS;
  ap.ap.beacon_interval = CONFIG_DEFAULT_AP_BEACON_INTERVAL;
  ap.ap.authmode = open ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

  if (inet_pton(AF_INET, CONFIG_DEFAULT_AP_IP, &ap_ip.ip) != 1 ||
      inet_pton(AF_INET, CONFIG_DEFAULT_AP_GATEWAY, &ap_ip.gw) != 1 ||
      inet_pton(AF_INET, CONFIG_DEFAULT_AP_NETMASK, &ap_ip.netmask) != 1)
  {
    ESP_LOGE(TAG, "Invalid AP IPv4 configuration");
    return false;
  }

  err = tcpip_adapter_dhcps_stop(TCPIP_ADAPTER_IF_AP);
  if (err != ESP_OK && err != ESP_ERR_TCPIP_ADAPTER_DHCP_ALREADY_STOPPED)
    return wm_ok("DHCP stop", err);
  if (!wm_ok("AP IP config", tcpip_adapter_set_ip_info(TCPIP_ADAPTER_IF_AP, &ap_ip)))
    return false;
  err = tcpip_adapter_dhcps_start(TCPIP_ADAPTER_IF_AP);
  if (err != ESP_OK && err != ESP_ERR_TCPIP_ADAPTER_DHCP_ALREADY_STARTED)
    return wm_ok("DHCP start", err);

  if (!wm_ok("Initial APSTA mode", esp_wifi_set_mode(WIFI_MODE_APSTA)) ||
      !wm_ok("AP config", esp_wifi_set_config(ESP_IF_WIFI_AP, &ap)) ||
      !wm_ok("AP bandwidth", esp_wifi_set_bandwidth(WIFI_IF_AP, DEFAULT_AP_BANDWIDTH)) ||
      !wm_ok("STA power save", esp_wifi_set_ps(DEFAULT_STA_POWER_SAVE)) ||
      !wm_ok("Initial STA mode", esp_wifi_set_mode(WIFI_MODE_STA)))
    return false;
  current_mode = WIFI_MODE_STA;

  taskENTER_CRITICAL();
  memset(&pending, 0, sizeof(pending));
  accept_events = true;
  taskEXIT_CRITICAL();

  if (!wm_ok("Wi-Fi start", esp_wifi_start()))
  {
    taskENTER_CRITICAL();
    accept_events = false;
    taskEXIT_CRITICAL();
    return false;
  }
  return true;
}

static void wm_set_lifecycle(wm_lifecycle_t state)
{
  taskENTER_CRITICAL();
  lifecycle = state;
  taskEXIT_CRITICAL();
}

static bool wm_should_run(void)
{
  bool requested;
  taskENTER_CRITICAL();
  requested = run_requested;
  taskEXIT_CRITICAL();
  return requested;
}

static bool wm_stop_radio(void)
{
  /* If HTTP cannot be stopped, retain live state and retry, rather than
   * freeing objects still reachable from an HTTP or SDK callback. */
  if (!wm_ok("HTTP stop", http_app_stop_sync()))
    return false;
  http_running = false;
  service_mode = WM_SERVICE_NONE;
  service_ip = 0;
  if (dns_running)
  {
    dns_server_stop();
    dns_running = false;
  }
  wm_stop_retry();
  wm_stop_shutdown();
  wm_cancel_scan();
  taskENTER_CRITICAL();
  accept_events = false;
  memset(&pending, 0, sizeof(pending));
  taskEXIT_CRITICAL();

  if (!wm_ok("Wi-Fi stop", esp_wifi_stop()))
    return false;

  recovering_sta = http_stop_pending = false;
  connecting = sta_allowed = ap_started = false;
  scan_pending = scan_cancel_pending = service_dirty = ap_fallback_pending = false;
  sta_ip = 0;
  retries = 0;
  sta_ip_dirty = !wm_try_update_sta_ip_string(0);
  xEventGroupClearBits(wifi_manager_event_group, BIT0 | BIT1 | BIT2 | BIT3 |
                                                     BIT4 | BIT5 | BIT6 | BIT7 | BIT8);
  return true;
}

static void wm_discard_message(const queue_message *msg)
{
  if (msg->code == WM_EVENT_STA_DISCONNECTED || msg->code == WM_EVENT_STA_GOT_IP)
    free(msg->param);
}

/* Public manager task entry; starts only through wifi_manager_start(). */
void wifi_manager(void *pvParameters)
{
  queue_message msg;
  (void)pvParameters;

  if (!wm_init_stack())
  {
    wm_set_lifecycle(WM_LIFE_FAILED);
    ESP_LOGE(TAG, "Wi-Fi stack initialization failed; reboot required");
    for (;;)
      vTaskDelay(wm_ticks(1000));
  }

  wm_set_lifecycle(WM_LIFE_IDLE);
  for (;;)
  {
    if (!wm_should_run())
    {
      if (xQueueReceive(wifi_manager_queue, &msg, portMAX_DELAY) == pdPASS)
        wm_discard_message(&msg);
      continue;
    }

    wm_set_lifecycle(WM_LIFE_STARTING);
    if (!wm_start_radio())
    {
      wm_set_lifecycle(WM_LIFE_FAILED);
      ESP_LOGE(TAG, "Wi-Fi startup failed; reboot required");
      for (;;)
        vTaskDelay(wm_ticks(1000));
    }

    wm_set_lifecycle(WM_LIFE_RUNNING);
    msg.code = WM_ORDER_LOAD_AND_RESTORE_STA;
    msg.param = NULL;
    wm_dispatch(&msg);

#ifdef MEMORY_RESOURCE_DIAGNOSTICS
    TickType_t last_sample = xTaskGetTickCount();
    memory_sample("wifi-manager-start");
#endif
    while (wm_should_run())
    {
#ifdef MEMORY_RESOURCE_DIAGNOSTICS
      const TickType_t now = xTaskGetTickCount();
      if ((TickType_t)(now - last_sample) >= pdMS_TO_TICKS(5000))
      {
        last_sample = now;
        memory_sample("wifi-manager");
      }
#endif
      wm_check_sta_settings();
      wm_process_pending();
      wm_process_deadlines();
      mqtt_service_reconcile();
      if (xQueueReceive(wifi_manager_queue, &msg, wm_ticks(WM_POLL_MS)) == pdPASS)
      {
        if (wm_should_run())
          wm_dispatch(&msg);
        else
          wm_discard_message(&msg);
      }
    }

    wm_set_lifecycle(WM_LIFE_STOPPING);
    mqtt_service_sta_lost();
    while (!wm_stop_radio())
      vTaskDelay(wm_ticks(WM_SERVICE_RETRY_MS));

    while (xQueueReceive(wifi_manager_queue, &msg, 0) == pdPASS)
      wm_discard_message(&msg);
    wm_set_lifecycle(WM_LIFE_IDLE);
  }
}

/* Initial creation rollback is safe before registering any SDK callback. */
static void wm_release_unstarted_objects(void)
{
  if (wifi_manager_retry_timer != NULL)
  {
    (void)xTimerDelete(wifi_manager_retry_timer, portMAX_DELAY);
    wifi_manager_retry_timer = NULL;
  }
  if (wifi_manager_shutdown_ap_timer != NULL)
  {
    (void)xTimerDelete(wifi_manager_shutdown_ap_timer, portMAX_DELAY);
    wifi_manager_shutdown_ap_timer = NULL;
  }
  if (wifi_manager_sta_ip_mutex != NULL)
  {
    vSemaphoreDelete(wifi_manager_sta_ip_mutex);
    wifi_manager_sta_ip_mutex = NULL;
  }
  if (wifi_manager_event_group != NULL)
  {
    vEventGroupDelete(wifi_manager_event_group);
    wifi_manager_event_group = NULL;
  }
  if (wifi_manager_queue != NULL)
  {
    vQueueDelete(wifi_manager_queue);
    wifi_manager_queue = NULL;
  }
}

void wifi_manager_start(void)
{
  taskENTER_CRITICAL();
  if (lifecycle == WM_LIFE_IDLE)
  {
    run_requested = true;
    taskEXIT_CRITICAL();
    wm_wake();
    return;
  }
  if (lifecycle != WM_LIFE_NEW)
  {
    taskEXIT_CRITICAL();
    return;
  }
  lifecycle = WM_LIFE_CREATING;
  run_requested = true;
  taskEXIT_CRITICAL();

  wifi_manager_queue = xQueueCreate(WM_QUEUE_LENGTH, sizeof(queue_message));
  wifi_manager_event_group = xEventGroupCreate();
  wifi_manager_sta_ip_mutex = xSemaphoreCreateMutex();
  wifi_manager_retry_timer = xTimerCreate("wm_retry",
                                          wm_ticks(CONFIG_WIFI_MANAGER_RETRY_TIMER), pdFALSE, NULL, wifi_manager_timer_retry_cb);
  wifi_manager_shutdown_ap_timer = xTimerCreate("wm_ap",
                                                wm_ticks(CONFIG_WIFI_MANAGER_SHUTDOWN_AP_TIMER), pdFALSE, NULL,
                                                wifi_manager_timer_shutdown_ap_cb);

  if (wifi_manager_queue == NULL || wifi_manager_event_group == NULL ||
      wifi_manager_sta_ip_mutex == NULL || wifi_manager_retry_timer == NULL ||
      wifi_manager_shutdown_ap_timer == NULL ||
      xTaskCreate(wifi_manager, "wifi_manager", WM_TASK_STACK, NULL,
                  CONFIG_WIFI_MANAGER_TASK_PRIORITY, &task_wifi_manager) != pdPASS)
  {
    wm_release_unstarted_objects();
    taskENTER_CRITICAL();
    task_wifi_manager = NULL;
    run_requested = false;
    lifecycle = WM_LIFE_NEW;
    taskEXIT_CRITICAL();
    ESP_LOGE(TAG, "Cannot allocate Wi-Fi manager resources");
  }
}

/* Cooperative stop, not SDK deinitialization. Objects stay valid across
 * restart because legacy SDK callbacks and IP readers may still exist.
 * Do not synchronously call destroy from an HTTP handler: the manager may
 * need to wait for that handler to finish. */
void wifi_manager_destroy(void)
{
  TickType_t started = xTaskGetTickCount();
  wm_lifecycle_t state;
  taskENTER_CRITICAL();
  run_requested = false;
  state = lifecycle;
  taskEXIT_CRITICAL();

  if (state == WM_LIFE_NEW || state == WM_LIFE_CREATING || state == WM_LIFE_FAILED)
    return;
  wm_wake();
  if (xTaskGetCurrentTaskHandle() == task_wifi_manager)
    return;

  do
  {
    taskENTER_CRITICAL();
    state = lifecycle;
    taskEXIT_CRITICAL();
    if (state == WM_LIFE_IDLE || state == WM_LIFE_FAILED)
      return;
    vTaskDelay(1);
  } while (!wm_elapsed(started, WM_DESTROY_WAIT_MS));
  ESP_LOGW(TAG, "Wi-Fi stop still pending");
}

static BaseType_t wm_send(message_code_t code, void *param, bool front)
{
  queue_message msg = {.code = code, .param = param};
  BaseType_t result = pdFAIL;

  /* Zero-timeout prevents deadlock from timer/event/manager/HTTP tasks.
   * The queue remains allocated while the module is running or idle.
   * On failure the caller retains ownership of param. */
  if ((unsigned int)code >= WM_MESSAGE_CODE_COUNT)
    return pdFAIL;
  taskENTER_CRITICAL();
  if (lifecycle == WM_LIFE_RUNNING && run_requested && wifi_manager_queue != NULL)
  {
    result = front ? xQueueSendToFront(wifi_manager_queue, &msg, 0) : xQueueSend(wifi_manager_queue, &msg, 0);
  }
  taskEXIT_CRITICAL();
  if (result != pdPASS)
    ESP_LOGW(TAG, "Wi-Fi message rejected: %d", (int)code);
  return result;
}

BaseType_t wifi_manager_send_message_to_front(message_code_t code, void *param)
{
  return wm_send(code, param, true);
}

BaseType_t wifi_manager_send_message(message_code_t code, void *param)
{
  return wm_send(code, param, false);
}
