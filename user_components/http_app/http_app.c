/*
 * @FilePath: http_app.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <esp_log.h>
#include <esp_system.h>
#include <errno.h>
#include <sys/time.h>
#include <unistd.h>
#include <sys/param.h>
#include <sys/socket.h>

#include <esp_http_server.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"

#include "../json_maker/json_maker.h"
#include "../wifi_manager/wifi_manager.h"
#include "../shell/shell.h"
#include "../settings/settings.h"
#include "../mqtt_control/mqtt_control.h"
#include "../mqtt_control/mqtt_service.h"
#include "../settings/mqtt_settings.h"
#include "../ota_http_updater/ota_http_updater.h"
#include "http_led_map.h"
#include "direct_atag.h"

#include "http_app.h"

/* Module configuration */
#define HTTP_OTA_BUFFER_SIZE 4096U
#define HTTP_OTA_IDLE_MS 15000U
#define HTTP_OTA_TOTAL_MS 180000U
#define HTTP_SESSION_MS 300000U
#define HTTP_COMMAND_SIZE 96U
#define HTTP_HOST_SIZE 64U
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* HTTP rendering configuration: single source of truth.
 * X(type, id, handler, status, content_type, header1, value1, header2, value2)
 * A NULL handler means the response is generated outside page dispatch.
 * A named header with a NULL value uses the runtime redirect location.
 * Keep page IDs stable for webfiles.h. */
#define HTTP_PAGE_RENDERING(X)                                                               \
  X(HTTP_RESPONSE_REDIRECT, 0x00, NULL, "302 Found", NULL,                                   \
    "Location", NULL, "Cache-Control", "no-store")                                           \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_HTML, 0x01, http_get_gzip_page, "200 OK", "text/html",          \
    "Content-Encoding", "gzip", "Cache-Control", "no-store")                                 \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_CSS, 0x02, http_get_gzip_page, "200 OK", "text/css",            \
    "Content-Encoding", "gzip", "Cache-Control", "no-cache")                                 \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_JS, 0x03, http_get_gzip_page, "200 OK", "text/javascript",      \
    "Content-Encoding", "gzip", "Cache-Control", "no-cache")                                 \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_JSON, 0x04, http_get_gzip_page, "200 OK", "application/json",   \
    "Content-Encoding", "gzip", "Cache-Control", "no-cache")                                 \
  X(DEFF_HTTP_PAGE_TYPE_JSON, 0x05, http_get_json, "200 OK", "application/json",             \
    "Cache-Control", "no-store, no-cache, must-revalidate, max-age=0", "Pragma", "no-cache") \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_LANG, 0x06, http_get_gzip_lang, "200 OK", "application/json",   \
    "Content-Encoding", "gzip", "Cache-Control", "no-store")                                 \
  X(DEFF_HTTP_PAGE_TYPE_GZIP_ICO, 0x07, http_get_gzip_page, "200 OK", "image/x-icon",        \
    "Content-Encoding", "gzip", "Cache-Control", "no-cache")                                 \
  X(DEFF_HTTP_PAGE_TYPE_CMND, 0x08, NULL, "200 OK", "text/plain",                            \
    "Cache-Control", "no-store", NULL, NULL)                                                 \
  X(HTTP_RESPONSE_UNAVAILABLE, 0x09, NULL, "503 Service Unavailable", "text/plain",          \
    "Cache-Control", "no-store", NULL, NULL)                                                 \
  X(HTTP_RESPONSE_MODES, 0x0a, http_get_modes, "200 OK", "application/json",                 \
    "Cache-Control", "no-store", NULL, NULL)                                                 \
  X(HTTP_RESPONSE_DISCOVERY, 0x0b, NULL, "200 OK", "application/json",                       \
    "Cache-Control", "no-store", NULL, NULL)

#define HTTP_RENDER_ENUM(id, number, handler, status, mime, h1, v1, h2, v2) id = number,
typedef enum
{
  HTTP_PAGE_RENDERING(HTTP_RENDER_ENUM)
  HTTP_RESPONSE_TYPE_COUNT
} t_http_response_type;
#undef HTTP_RENDER_ENUM

#include "webfiles.h"
#include "../WS2812FX-idf/ws2812fx_modes.h"

/* Private macros */
#define DEFF_PAGE_URL(_url, _type, _data) \
  {.url = (_url), .type = (_type), .data = (void *)(_data)}

/* Types */
typedef char *(t_fun_get_json_data)(void);

typedef esp_err_t (*t_http_get_page_handler)(httpd_req_t *, const t_http_page_url *);

typedef struct
{
  const char *name;
  const char *value;
} t_http_response_header;

typedef struct
{
  t_http_get_page_handler handler;
  const char *status;
  const char *content_type;
  t_http_response_header headers[2];
} t_http_response_template;

/* External function declarations */
extern void app_reboot(void);

/* Private function declarations */
static uint32_t http_session_owner(void);
static void http_session_clear(void);
static void http_session_refresh(uint32_t ip);
static bool http_session_touch(uint32_t ip);
static esp_err_t http_get_client_ip(httpd_req_t *req, uint32_t *ip);
static int http_hex_digit(char c);
static bool http_decode_command(const char *uri, char *out, size_t capacity);
static bool http_host_matches(const char *host, const char *ip);
static bool http_page_is_public(const t_http_page_url *pg);
static esp_err_t http_get_command(httpd_req_t *req);
static void http_reboot_task(void *arg);
static esp_err_t httpd_resp_send_message(httpd_req_t *req, const char *p, size_t len);
static esp_err_t httpd_resp_send_503(httpd_req_t *req);
static esp_err_t httpd_resp_send_lang(httpd_req_t *req);
static esp_err_t http_server_fw_download(httpd_req_t *req);
static esp_err_t http_get_json(httpd_req_t *req, const t_http_page_url *pg);
static esp_err_t http_get_modes(httpd_req_t *req, const t_http_page_url *pg);
static esp_err_t http_get_gzip_lang(httpd_req_t *req, const t_http_page_url *pg);
static esp_err_t http_server_delete_handler(httpd_req_t *req);
static esp_err_t http_post_reject(httpd_req_t *req, bool unavailable);
static esp_err_t http_server_post_handler(httpd_req_t *req);
static esp_err_t http_server_get_handler(httpd_req_t *req);
static void http_app_stop_task(void *arg);
static esp_err_t http_app_register_uri_routes(void);
static esp_err_t http_get_gzip_page(httpd_req_t *req, const t_http_page_url *pg);
static const t_http_response_template *http_get_response_template(int type);
static esp_err_t httpd_resp_send_template(httpd_req_t *req, int type,
                                          const char *body, size_t len, const char *location);

/* Constants and lookup tables */
static const char TAG[] = "http_server";

const char http_root_url[] = CONFIG_WEBAPP_LOCATION;
const char http_run_cmd_url[] = CONFIG_WEBAPP_LOCATION "run?cmd=";

/* command endpoint path (without the query part) - used for the URI registration */
const char http_run_path_url[] = CONFIG_WEBAPP_LOCATION "run";

/* Captive portal detection URIs (Android, iOS/macOS, Windows, Firefox).
 * Served by the common GET handler: a foreign Host header triggers a redirect
 * to the device portal (see http_server_get_handler) */
static const char *const http_captive_probe_urls[] = {
    "/generate_204",        /* Android */
    "/gen_204",             /* Android (fallback) */
    "/hotspot-detect.html", /* iOS/macOS */
    "/connecttest.txt",     /* Windows */
    "/ncsi.txt",            /* Windows 8+ */
    "/redirect",            /* Windows */
    "/canonical.html",      /* Firefox */
};

/* Response bodies (not rendering configuration) */
static const char http_pragma_ok[] = "OK";
static const char http_pragma_error[] = "Error";
static const char http_upload_success[] = "File uploaded successfully - reboot in 5s!";
static const char http_upload_reboot_required[] = "File uploaded successfully - manual reboot required!";

const t_http_page_url http_def_page_urls[] = {
    DEFF_PAGE_URL(http_root_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &page_data_loginhtml),
    DEFF_PAGE_URL_ABOUTHTML,
    DEFF_PAGE_URL_INDEXHTML,
    DEFF_PAGE_URL_LOGINHTML,
    DEFF_PAGE_URL_MODESHTML,
    DEFF_PAGE_URL_SETTINGSHTML,
    DEFF_PAGE_URL_LEDMAPHTML,
    DEFF_PAGE_URL_UPGRADEHTML,
    DEFF_PAGE_URL_WHEELHTML,
    DEFF_PAGE_URL_CONTROLJS,
    DEFF_PAGE_URL_MODESJS,
    DEFF_PAGE_URL_SETTINGSJS,
    DEFF_PAGE_URL_LEDMAPJS,
    DEFF_PAGE_URL_SITEJS,
    DEFF_PAGE_URL_UPGRADEJS,
    DEFF_PAGE_URL_WHEELJS,
    DEFF_PAGE_URL_STYLECSS,
    DEFF_PAGE_URL_SETT_MENUJSON,
    DEFF_PAGE_URL(http_modesjson_url, HTTP_RESPONSE_MODES, NULL),
    DEFF_PAGE_URL(http_statejson_url, DEFF_HTTP_PAGE_TYPE_JSON, get_state_json_data),
    DEFF_PAGE_URL(CONFIG_WEBAPP_LOCATION "info.json", DEFF_HTTP_PAGE_TYPE_JSON, get_info_json_data),
    DEFF_PAGE_URL(http_sett_authjson_url, DEFF_HTTP_PAGE_TYPE_JSON, get_sett_auth_json_data),
    DEFF_PAGE_URL(http_sett_apjson_url, DEFF_HTTP_PAGE_TYPE_JSON, get_sett_ap_json_data),
    DEFF_PAGE_URL(http_sett_nwjson_url, DEFF_HTTP_PAGE_TYPE_JSON, get_sett_nw_json_data),
    DEFF_PAGE_URL(http_sett_sysjson_url, DEFF_HTTP_PAGE_TYPE_JSON, get_sett_sys_json_data),
    DEFF_PAGE_URL(http_defaultlang_url, DEFF_HTTP_PAGE_TYPE_GZIP_LANG, NULL),
    DEFF_PAGE_URL(http_run_cmd_url, DEFF_HTTP_PAGE_TYPE_CMND, NULL),
};

const t_http_page_url http_login_page_urls[] = {
    DEFF_PAGE_URL(http_root_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &page_data_loginhtml),
    DEFF_PAGE_URL_LOGINHTML,
    DEFF_PAGE_URL_STYLECSS,
    DEFF_PAGE_URL_SITEJS,
    DEFF_PAGE_URL(http_defaultlang_url, DEFF_HTTP_PAGE_TYPE_GZIP_LANG, (void *)NULL),
};

/* Generate the response descriptors and handler dispatch from the same list. */
#define HTTP_RENDER_ENTRY(id, number, fn, status_text, mime, h1, v1, h2, v2) \
  [id] = {.handler = (fn), .status = (status_text), .content_type = (mime), .headers = {{(h1), (v1)}, {(h2), (v2)}}},

static const t_http_response_template http_response_templates[HTTP_RESPONSE_TYPE_COUNT] = {
    HTTP_PAGE_RENDERING(HTTP_RENDER_ENTRY)};

#undef HTTP_RENDER_ENTRY

/* Module state */
/* @brief the HTTP server handle */
static httpd_handle_t httpd_handle = NULL;

/* Redirect URL of the Wi-Fi manager */
char *http_redirect_url = NULL;
TimerHandle_t http_server_logout_timer = NULL;
static uint32_t login_ip_u32 = 0;
static TickType_t login_last_activity;
static bool reboot_pending; /* Only accessed by the HTTP server task. */
static char redirect_buffer[sizeof("http://255.255.255.255") + sizeof(CONFIG_WEBAPP_LOCATION)];
static enum
{
  HTTP_STOPPED,
  HTTP_STARTING,
  HTTP_RUNNING,
  HTTP_STOPPING
} server_state = HTTP_STOPPED;

/* Function implementations */

/* Session state is shared by the HTTP task and timer service task. */
static uint32_t http_session_owner(void)
{
  uint32_t owner;
  taskENTER_CRITICAL();
  if (login_ip_u32 != 0 &&
      (TickType_t)(xTaskGetTickCount() - login_last_activity) >= pdMS_TO_TICKS(HTTP_SESSION_MS))
  {
    login_ip_u32 = 0;
    led_animator_http_realtime_cancel();
  }
  owner = login_ip_u32;
  taskEXIT_CRITICAL();
  return owner;
}

static void http_session_clear(void)
{
  taskENTER_CRITICAL();
  login_ip_u32 = 0;
  led_animator_http_realtime_cancel();
  taskEXIT_CRITICAL();
}

static void http_session_reset_timer(void)
{
  if (http_server_logout_timer != NULL && xTimerReset(http_server_logout_timer, 0) != pdPASS)
  {
    /* Expiration is also checked on every access. */
    ESP_LOGW(TAG, "Could not reset logout timer");
  }
}

static void http_session_refresh(uint32_t ip)
{
  taskENTER_CRITICAL();
  login_ip_u32 = ip;
  login_last_activity = xTaskGetTickCount();
  taskEXIT_CRITICAL();
  http_session_reset_timer();
}

static bool http_session_touch(uint32_t ip)
{
  taskENTER_CRITICAL();
  TickType_t now = xTaskGetTickCount();
  bool valid = ip != 0 && login_ip_u32 == ip &&
               (TickType_t)(now - login_last_activity) < pdMS_TO_TICKS(HTTP_SESSION_MS);
  if (valid)
    login_last_activity = now;
  taskEXIT_CRITICAL();
  if (valid)
    http_session_reset_timer();
  return valid;
}

static esp_err_t http_get_client_ip(httpd_req_t *req, uint32_t *ip)
{
  struct sockaddr_in addr = {0};
  socklen_t len = sizeof(addr);
  int fd = httpd_req_to_sockfd(req);
  if (fd < 0 || getpeername(fd, (struct sockaddr *)&addr, &len) != 0 ||
      len < sizeof(addr) || addr.sin_family != AF_INET || addr.sin_addr.s_addr == 0)
  {
    return ESP_FAIL;
  }
  *ip = addr.sin_addr.s_addr;
  return ESP_OK;
}

static int http_hex_digit(char c)
{
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

/* Decode only the command payload, rejecting malformed escapes, control
 * characters, embedded NULs and truncation. */
static bool http_decode_command(const char *uri, char *out, size_t capacity)
{
  const size_t prefix_len = sizeof(http_run_cmd_url) - 1;
  size_t n = 0;
  if (capacity == 0 || strncmp(uri, http_run_cmd_url, prefix_len) != 0)
    return false;
  uri += prefix_len;
  while (*uri != '\0')
  {
    unsigned char c = (unsigned char)*uri++;
    if (c == '%')
    {
      if (uri[0] == '\0' || uri[1] == '\0')
        return false;
      int hi = http_hex_digit(uri[0]);
      int lo = http_hex_digit(uri[1]);
      if (hi < 0 || lo < 0)
        return false;
      c = (unsigned char)((hi << 4) | lo);
      uri += 2;
    }
    else if (c == '+')
      c = ' ';
    if (c < 0x20 || c == 0x7f || n >= capacity - 1)
      return false;
    out[n++] = (char)c;
  }
  out[n] = '\0';
  return n != 0;
}

static bool http_host_matches(const char *host, const char *ip)
{
  size_t n;
  unsigned port = 0;
  if (host == NULL || ip == NULL || *ip == '\0')
    return false;
  n = strlen(ip);
  if (strncmp(host, ip, n) != 0)
    return false;
  host += n;
  if (*host == '\0')
    return true;
  if (*host++ != ':' || *host == '\0')
    return false;
  while (*host != '\0')
  {
    if (*host < '0' || *host > '9')
      return false;
    port = port * 10U + (unsigned)(*host++ - '0');
    if (port > 65535U)
      return false;
  }
  return port != 0;
}

void logout_timer_ap_cb(TimerHandle_t xTimer)
{
  (void)xTimer;
  (void)http_session_owner();
}

static esp_err_t httpd_resp_send_message(httpd_req_t *req, const char *p, size_t len)
{
  return httpd_resp_send_template(req, DEFF_HTTP_PAGE_TYPE_CMND, p, len, NULL);
}

static esp_err_t httpd_resp_send_503(httpd_req_t *req)
{
  return httpd_resp_send_template(req, HTTP_RESPONSE_UNAVAILABLE,
                                  http_pragma_error, sizeof(http_pragma_error) - 1, NULL);
}

/* Both localized resources use the same synchronized language selection. */
static bool http_get_language(bool *english)
{
  t_settings sett;
  if (!settings_snapshot(&sett))
    return false;

  /* Preserve the previous fallback to Russian for unknown language values. */
  *english = (sett.lang == SETTINGS_LANG_EN);
  return true;
}

void get_json_lang(const char *lang[], size_t *sz)
{
  bool english;
  if (lang == NULL || sz == NULL)
    return;

  *lang = NULL;
  *sz = 0;
  if (!http_get_language(&english))
    return;

  *lang = english ? WEB_DATA(enlang) : WEB_DATA(rulang);
  *sz = english ? WEB_SIZE(enlang) : WEB_SIZE(rulang);
}

static const t_http_response_template *http_get_response_template(int type)
{
  if ((unsigned int)type >= HTTP_RESPONSE_TYPE_COUNT)
  {
    return NULL;
  }

  return &http_response_templates[type];
}

static esp_err_t httpd_resp_send_template(httpd_req_t *req, int type,
                                          const char *body, size_t len, const char *location)
{
  const t_http_response_template *response = http_get_response_template(type);
  esp_err_t err;
  if (response == NULL || (body == NULL && len != 0))
    return ESP_FAIL;
  if ((err = httpd_resp_set_status(req, response->status)) != ESP_OK)
    return err;
  if (response->content_type != NULL &&
      (err = httpd_resp_set_type(req, response->content_type)) != ESP_OK)
    return err;
  for (size_t i = 0; i < ARRAY_SIZE(response->headers); i++)
  {
    const t_http_response_header *header = &response->headers[i];
    if (header->name != NULL)
    {
      const char *value = header->value != NULL ? header->value : location;
      if (value == NULL)
        return ESP_FAIL;
      if ((err = httpd_resp_set_hdr(req, header->name, value)) != ESP_OK)
        return err;
    }
  }
  return httpd_resp_send(req, body, len);
}

static esp_err_t httpd_resp_send_lang(httpd_req_t *req)
{
  const char *lang = NULL;
  size_t len = 0;
  get_json_lang(&lang, &len);
  if (lang == NULL)
    return httpd_resp_send_503(req);
  return httpd_resp_send_template(req, DEFF_HTTP_PAGE_TYPE_GZIP_LANG, lang, len, NULL);
}

static void http_reboot_task(void *arg)
{
  (void)arg;
  vTaskDelay(pdMS_TO_TICKS(5000));
  app_reboot();
  vTaskDelete(NULL);
}

/* HTTP owns transport and deadlines; OTA owns image/flash state. */
static bool http_ota_timed_out(TickType_t started, TickType_t last_progress)
{
  TickType_t now = xTaskGetTickCount();
  return (TickType_t)(now - started) >= pdMS_TO_TICKS(HTTP_OTA_TOTAL_MS) ||
         (TickType_t)(now - last_progress) >= pdMS_TO_TICKS(HTTP_OTA_IDLE_MS);
}

static esp_err_t http_server_fw_download(httpd_req_t *req)
{
  size_t remaining = req->content_len;
  esp_err_t err;
  char *buf = NULL;
  bool started_session = false;
  TickType_t started = xTaskGetTickCount();
  TickType_t last_progress = started;

  if (reboot_pending)
  {
    (void)httpd_resp_send_503(req);
    return ESP_FAIL;
  }
  err = ota_http_updater_start(remaining);
  if (err != ESP_OK)
    goto failed;
  started_session = true;
  buf = malloc(HTTP_OTA_BUFFER_SIZE);
  if (buf == NULL)
  {
    err = ESP_ERR_NO_MEM;
    goto failed;
  }
  while (remaining != 0)
  {
    if (http_ota_timed_out(started, last_progress))
    {
      err = ESP_ERR_TIMEOUT;
      goto failed;
    }
    size_t chunk = remaining < HTTP_OTA_BUFFER_SIZE ? remaining : HTTP_OTA_BUFFER_SIZE;
    int count = httpd_req_recv(req, buf, chunk);
    if (count == HTTPD_SOCK_ERR_TIMEOUT)
      continue;
    if (count <= 0 || (size_t)count > chunk)
    {
      err = ESP_FAIL;
      goto failed;
    }
    if (http_ota_timed_out(started, last_progress))
    {
      err = ESP_ERR_TIMEOUT;
      goto failed;
    }
    err = ota_http_updater_write(buf, (size_t)count);
    if (err != ESP_OK)
    {
      /* The OTA module releases the session on any owner write error. */
      started_session = false;
      goto failed;
    }
    remaining -= (size_t)count;
    /* Total includes flash writes; idle limit measures waiting for input. */
    last_progress = xTaskGetTickCount();
  }
  if (http_ota_timed_out(started, last_progress))
  {
    err = ESP_ERR_TIMEOUT;
    goto failed;
  }
  free(buf);
  buf = NULL;
  err = ota_http_updater_finish();
  started_session = false;
  if (err != ESP_OK)
    goto failed;

  reboot_pending = true;
  if (xTaskCreate(http_reboot_task, "http_reboot", 2048, NULL,
                  CONFIG_WIFI_MANAGER_TASK_PRIORITY + 1, NULL) != pdPASS)
  {
    /* app_reboot() may stop HTTP synchronously: never invoke it from the
     * HTTP server task. The image is selected; ask for manual reboot. */
    ESP_LOGE(TAG, "Cannot schedule reboot; manual restart required");
    return httpd_resp_send_message(req, http_upload_reboot_required,
                                   sizeof(http_upload_reboot_required) - 1);
  }
  return httpd_resp_send_message(req, http_upload_success, sizeof(http_upload_success) - 1);

failed:
  if (started_session)
    (void)ota_http_updater_abort();
  free(buf);
  ESP_LOGE(TAG, "OTA failed: %s; no automatic reboot", esp_err_to_name(err));
  (void)httpd_resp_send_500(req);
  return ESP_FAIL; /* Never reuse a connection with an unread body. */
}

static esp_err_t http_get_gzip_page(httpd_req_t *req, const t_http_page_url *pg)
{
  const t_page_data *data = pg->data;

  if (data == NULL || data->page == NULL)
    return httpd_resp_send_503(req);
  return httpd_resp_send_template(req, pg->type, data->page, data->size, NULL);
}

static esp_err_t http_get_modes(httpd_req_t *req, const t_http_page_url *pg)
{
  bool english;
  size_t len;
  (void)pg;

  if (!http_get_language(&english))
    return httpd_resp_send_503(req);

  const char *json = ws2812fx_get_modes_json(english, &len);
  return httpd_resp_send_template(req, HTTP_RESPONSE_MODES, json, len, NULL);
}

static esp_err_t http_get_json(httpd_req_t *req, const t_http_page_url *pg)
{
  esp_err_t err;
  if (pg->data == NULL || !lock_json_buffer((TickType_t)10))
    return httpd_resp_send_503(req);
  t_fun_get_json_data *get_json = (t_fun_get_json_data *)pg->data;
  char *str_json = get_json();
  if (str_json == NULL)
    err = httpd_resp_send_503(req);
  else
  {
    err = ESP_OK;
    if (err == ESP_OK)
      err = httpd_resp_send_template(req, pg->type, str_json, strlen(str_json), NULL);
  }
  unlock_json_buffer();
  return err;
}

static esp_err_t http_get_discovery(httpd_req_t *req)
{
  static const t_http_page_url page =
      DEFF_PAGE_URL("/discovery.json", HTTP_RESPONSE_DISCOVERY, get_discovery_json_data);
  return http_get_json(req, &page);
}

static esp_err_t http_get_gzip_lang(httpd_req_t *req, const t_http_page_url *pg)
{
  (void)pg;
  return httpd_resp_send_lang(req);
}

static bool http_page_is_public(const t_http_page_url *pg)
{
  for (size_t i = 0; i < ARRAY_SIZE(http_login_page_urls); i++)
  {
    if (strcmp(pg->url, http_login_page_urls[i].url) == 0)
      return true;
  }
  return false;
}

static esp_err_t http_get_command(httpd_req_t *req)
{
  char command[HTTP_COMMAND_SIZE];
  if (!http_decode_command(req->uri, command, sizeof(command)))
    return httpd_resp_send_404(req);
  if (!lock_shell((TickType_t)10))
    return httpd_resp_send_503(req);
  bool ok = shell_req(command, NULL, 0);
  unlock_shell();
  return ok ? httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1)
            : httpd_resp_send_404(req);
}

static esp_err_t http_server_delete_handler(httpd_req_t *req)
{
  uint32_t ip;
  if (http_get_client_ip(req, &ip) == ESP_OK)
    (void)http_session_touch(ip);
  /* Preserve the legacy DELETE response; only the owner may refresh. */
  return httpd_resp_send_404(req);
}

bool http_led_map_authorized(httpd_req_t *req)
{
  uint32_t ip;
  return http_get_client_ip(req, &ip) == ESP_OK && http_session_touch(ip);
}

static esp_err_t http_post_reject(httpd_req_t *req, bool unavailable)
{
  esp_err_t err = unavailable ? httpd_resp_send_503(req) : httpd_resp_send_404(req);
  /* Do not leave an unread upload on a reusable connection. */
  return req->content_len != 0 ? ESP_FAIL : err;
}

static esp_err_t http_server_post_handler(httpd_req_t *req)
{
  uint32_t ip, owner;
  char command[HTTP_COMMAND_SIZE];
  if (http_get_client_ip(req, &ip) != ESP_OK)
    return ESP_FAIL;
  if (!http_decode_command(req->uri, command, sizeof(command)))
    return http_post_reject(req, false);
  if (req->content_len != 0 && strcmp(command, "ota") != 0)
    return http_post_reject(req, false);
  owner = http_session_owner();
  if (owner != 0 && owner != ip)
    return http_post_reject(req, true);
  /* Legacy password command: a separator followed by the password. */
  if (strncmp(command, "pswd", 4) == 0 && (command[4] == ' ' || command[4] == '=' || command[4] == ':'))
  {
    if (!settings_auth_password_matches(command + 5))
    {
      if (owner == ip)
        http_session_clear();
      return http_post_reject(req, false);
    }
    http_session_refresh(ip);
    return httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1);
  }
  if (owner != ip)
    return http_post_reject(req, true);
  if (strcmp(command, "logout") == 0)
  {
    http_session_clear();
    return httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1);
  }
  if (strcmp(command, "ota") == 0)
  {
    return http_session_touch(ip) ? http_server_fw_download(req) : http_post_reject(req, true);
  }
  return http_post_reject(req, false);
}

/* Lifecycle is serialized by the HTTP service state. The worker owns the
 * bound socket after task creation and signals completion after closing it. */
static TaskHandle_t udp_worker;
static bool udp_stopping;

static void http_udp_worker(void *arg)
{
  const int fd = (int)(intptr_t)arg;
  char packet[LED_UDP_MAX + 1];
  while (true)
  {
    taskENTER_CRITICAL();
    const bool stop = udp_stopping;
    taskEXIT_CRITICAL();
    if (stop)
      break;

    struct sockaddr_in peer = {0};
    socklen_t peer_size = sizeof(peer);
    int size = recvfrom(fd, packet, sizeof(packet), 0,
                        (struct sockaddr *)&peer, &peer_size);
    if (size < 0)
    {
      if (errno != EAGAIN && errno != EWOULDBLOCK)
        vTaskDelay(1);
      continue;
    }
    http_control_command_t command;
    taskENTER_CRITICAL();
    const bool stopping = udp_stopping;
    taskEXIT_CRITICAL();
    if (stopping)
      break;
    direct_atag_t direct;
    if (size > 0 && packet[0] == 'M')
    {
      if (direct_atag_parse((const uint8_t *)packet, size, &direct))
      {
        led_animator_udp_receive(peer.sin_addr.s_addr, direct.token, 0,
                                 direct.sequence, NULL, &direct.snapshot);
        continue;
      }
    }
    else if (udp_control_parse(packet, size, &command))
    {
      led_animator_udp_receive(peer.sin_addr.s_addr, command.token,
                               command.session, command.sequence, &command.mod, NULL);
      continue;
    }
    led_animator_udp_receive(0, NULL, 0, 0, NULL, NULL);
  }
  close(fd);
  taskENTER_CRITICAL();
  udp_worker = NULL;
  taskEXIT_CRITICAL();
  vTaskDelete(NULL);
}

static bool http_udp_start(void)
{
  const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0)
    return false;
  const struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(LED_UDP_PORT),
                                     .sin_addr.s_addr = htonl(INADDR_ANY)};
  const struct timeval timeout = {.tv_usec = 20000};
  const int broadcast = 1;
  udp_stopping = false;
  if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast)) == 0 &&
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
      bind(fd, (const struct sockaddr *)&address, sizeof(address)) == 0 &&
      xTaskCreate(http_udp_worker, "mod_udp", 3072, (void *)(intptr_t)fd, 3, &udp_worker) == pdPASS)
    return true;
  close(fd);
  return false;
}

static void http_udp_stop(void)
{
  taskENTER_CRITICAL();
  udp_stopping = true;
  taskEXIT_CRITICAL();
  led_animator_udp_cancel();
  for (;;)
  {
    taskENTER_CRITICAL();
    const bool stopped = udp_worker == NULL;
    taskEXIT_CRITICAL();
    if (stopped)
      return;
    vTaskDelay(1);
  }
}

static esp_err_t http_control_post(httpd_req_t *req)
{
  if (!http_led_map_authorized(req))
  {
    led_animator_realtime_rejected();
    return http_post_reject(req, false);
  }
  char data[MQTT_CONTROL_MAX];
  if (!req->content_len || req->content_len > sizeof(data))
  {
    led_animator_realtime_rejected();
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_send(req, NULL, 0);
  }
  size_t used = 0;
  const TickType_t started = xTaskGetTickCount();
  while (used < req->content_len)
  {
    size_t remaining = req->content_len - used;
    int n = httpd_req_recv(req, data + used, remaining);
    if (n <= 0 || (size_t)n > remaining ||
        (TickType_t)(xTaskGetTickCount() - started) >= pdMS_TO_TICKS(5000))
    {
      led_animator_realtime_rejected();
      return ESP_FAIL;
    }
    used += (size_t)n;
  }
  http_control_command_t command;
  if (!http_control_parse(data, used, &command))
  {
    led_animator_realtime_rejected();
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_send(req, NULL, 0);
  }
  uint32_t ip = 0;
  http_get_client_ip(req, &ip);
  bool accepted;
  if (command.realtime < 0)
    accepted = led_animator_apply_control(&command.control, NULL, 0);
  else if (!command.realtime)
    accepted = led_animator_udp_end(ip, command.session) ||
               led_animator_realtime_end(command.session);
  else if (command.session)
    accepted = led_animator_http_submit(ip, command.session, command.sequence, &command.control, &command.mod);
  else
  {
    char token[33];
    uint32_t session = 0;
    if (!command.udp_transport)
      session = led_animator_realtime_begin();
    else
    {
      const bool external_token = command.direct && command.stream;
      if (!external_token)
      {
        static const char hex[] = "0123456789abcdef";
        uint8_t random[16];
        esp_fill_random(random, sizeof(random));
        for (size_t i = 0; i < sizeof(random); ++i)
        {
          token[2 * i] = hex[random[i] >> 4];
          token[2 * i + 1] = hex[random[i] & 15];
        }
        token[32] = 0;
      }
      taskENTER_CRITICAL();
      if (udp_worker && !udp_stopping && server_state == HTTP_RUNNING)
        session = command.direct ?
            led_animator_direct_begin(ip, command.stream, external_token ? command.token : token, command.mask) :
            led_animator_udp_begin(ip, token);
      taskEXIT_CRITICAL();
    }
    if (session)
    {
      char response[160];
      int length = snprintf(response, sizeof(response), "{\"session\":%lu}", (unsigned long)session);
      if (command.direct && command.stream)
        length = snprintf(response, sizeof(response),
                          "{\"session\":%lu,\"transport\":\"direct\",\"version\":%u,\"port\":%u,\"stream\":%u,\"mask\":%u}",
                          (unsigned long)session, DIRECT_ATAG_VERSION, LED_UDP_PORT, (unsigned)command.stream, command.mask);
      else if (command.direct)
        length = snprintf(response, sizeof(response),
                          "{\"session\":%lu,\"transport\":\"direct\",\"version\":%u,\"port\":%u,\"stream\":%lu,\"mask\":%u,\"token\":\"%s\"}",
                          (unsigned long)session, DIRECT_ATAG_VERSION, LED_UDP_PORT, (unsigned long)session, command.mask, token);
      else if (command.udp_transport)
        length = snprintf(response, sizeof(response),
                          "{\"session\":%lu,\"transport\":\"udp\",\"version\":%u,\"port\":%u,\"token\":\"%s\"}",
                          (unsigned long)session, LED_UDP_VERSION, LED_UDP_PORT, token);
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_hdr(req, "Cache-Control", "no-store");
      return httpd_resp_send(req, response, length);
    }
    accepted = false;
  }
  if (accepted)
    return httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1);
  led_animator_realtime_rejected();
  if (command.realtime < 0)
    return httpd_resp_send_503(req);
  httpd_resp_set_status(req, "409 Conflict");
  return httpd_resp_send(req, NULL, 0);
}

static esp_err_t http_control_get(httpd_req_t *req)
{
  if (!http_led_map_authorized(req))
    return httpd_resp_send_404(req);
  led_realtime_stats_t stats;
  led_animator_realtime_stats(&stats);
  led_udp_stats_t udp;
  led_animator_udp_stats(&udp);
  char response[1024];
  int length = snprintf(response, sizeof(response),
      "{\"accepted\":%lu,\"rejected\":%lu,\"applied\":%lu,\"superseded\":%lu,"
      "\"timeouts\":%lu,\"last_apply_ticks\":%lu,\"max_apply_ticks\":%lu,"
      "\"tick_hz\":%lu,\"frames_ok\":%lu,\"modulation_version\":1,"
      "\"udp\":{\"version\":%u,\"port\":%u,\"active\":%s,\"received\":%lu,"
      "\"valid\":%lu,\"applied\":%lu,\"duplicate\":%lu,\"stale\":%lu,"
      "\"format_errors\":%lu,\"auth_errors\":%lu,\"timeouts\":%lu,\"sequence\":%lu,\"last_end\":",
      (unsigned long)stats.accepted, (unsigned long)stats.rejected,
      (unsigned long)stats.applied, (unsigned long)stats.superseded,
      (unsigned long)stats.timeouts, (unsigned long)stats.last_apply_ticks,
      (unsigned long)stats.max_apply_ticks, (unsigned long)configTICK_RATE_HZ,
      (unsigned long)stats.frames_ok, LED_UDP_VERSION, LED_UDP_PORT, udp.active ? "true" : "false",
      (unsigned long)udp.received, (unsigned long)udp.valid, (unsigned long)udp.applied,
      (unsigned long)udp.duplicate, (unsigned long)udp.stale, (unsigned long)udp.format,
      (unsigned long)udp.auth, (unsigned long)udp.timeouts, (unsigned long)udp.sequence);
  if (length < 0 || (size_t)length >= sizeof(response))
    return httpd_resp_send_503(req);
  const led_udp_session_end_t *end = &udp.last_end;
  size_t used = length;
  if (!end->end_reason)
    length = snprintf(response + used, sizeof(response) - used, "null}}");
  else
    length = snprintf(response + used, sizeof(response) - used,
        "{\"end_reason\":\"%s\",\"session_id\":%lu,\"last_sequence\":%lu,"
        "\"duration_ms\":%lu,\"last_packet_age_ms\":%lu,\"max_packet_gap_ms\":%lu,"
        "\"rx_valid\":%lu,\"rx_invalid\":%lu,\"rx_sequence_errors\":%lu,"
        "\"rx_token_errors\":%lu,\"rx_ip_errors\":%lu}}}",
        end->end_reason, (unsigned long)end->session_id, (unsigned long)end->last_sequence,
        (unsigned long)end->duration_ms, (unsigned long)end->last_packet_age_ms,
        (unsigned long)end->max_packet_gap_ms, (unsigned long)end->rx_valid,
        (unsigned long)end->rx_invalid, (unsigned long)end->rx_sequence_errors,
        (unsigned long)end->rx_token_errors, (unsigned long)end->rx_ip_errors);
  if (length < 0 || (size_t)length >= sizeof(response) - used)
    return httpd_resp_send_503(req);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, response, used + length);
}

/* Bound the request before reading form data or allocating profile storage. */
static bool http_read_form(httpd_req_t *req, char *out)
{
  size_t used = 0;
  const TickType_t start = xTaskGetTickCount();
  while (used < req->content_len) {
    size_t remaining = req->content_len - used;
    int n = httpd_req_recv(req, out + used, remaining);
    if (n <= 0 || (size_t)n > remaining ||
        (TickType_t)(xTaskGetTickCount() - start) >= pdMS_TO_TICKS(5000)) return false;
    used += (size_t)n;
  }
  if (memchr(out, '\0', used)) return false;
  out[used] = '\0';
  return true;
}

static bool http_form_value(char *out, size_t capacity, const char *encoded)
{
  size_t written = 0;
  while (*encoded) {
    unsigned char ch = *encoded++;
    if (ch == '%') {
      if (!encoded[0] || !encoded[1]) return false;
      int high = http_hex_digit(encoded[0]), low = http_hex_digit(encoded[1]);
      if (high < 0 || low < 0) return false;
      encoded += 2;
      ch = (unsigned char)((high << 4) | low);
    } else if (ch == '+') ch = ' ';
    if (ch < 32 || ch == 127 || written + 1 >= capacity) return false;
    out[written++] = ch;
  }
  out[written] = '\0';
  return true;
}

typedef enum { WEB_TEXT, WEB_BOOL, WEB_INT } http_setting_type_t;
typedef struct {
  const char *key;
  settings_field_span_t span;
  http_setting_type_t type;
  int minimum;
  int maximum;
  char *(*enum_value)(int);
} http_setting_field_t;

#define WEB_FIELD(key, member, type, min, max, lookup) \
  {key, {offsetof(t_settings, member), sizeof(((t_settings *)0)->member)}, type, min, max, lookup}
static const http_setting_field_t web_auth[] = {
  WEB_FIELD("pswd", auth.pswd, WEB_TEXT, 8, 0, NULL)
};
static const http_setting_field_t web_ap[] = {
  WEB_FIELD("ssid", ap.ssid, WEB_TEXT, 1, 0, NULL), WEB_FIELD("pswd", ap.pswd, WEB_TEXT, 8, 1, NULL)
};
static const http_setting_field_t web_nw[] = {
  WEB_FIELD("enbl", nw_enable, WEB_BOOL, 0, 0, NULL), WEB_FIELD("ssid", nw.ssid, WEB_TEXT, 0, 1, NULL),
  WEB_FIELD("pswd", nw.pswd, WEB_TEXT, 8, 1, NULL)
};
static const http_setting_field_t web_sys[] = {
  WEB_FIELD("lang", lang, WEB_INT, 0, SETTINGS_LANG_COUNT - 1, settings_lang_val_get),
  WEB_FIELD("led_cnt", leds.cnt, WEB_INT, 1, WS2812_MAX_LEDS, NULL),
  WEB_FIELD("led_order", leds.order, WEB_INT, 0, SETTINGS_LED_ORDER_COUNT - 1, settings_leds_order_val_get)
};
#undef WEB_FIELD

typedef struct {
  const char *uri;
  const http_setting_field_t *fields;
  size_t count;
} http_settings_route_t;
static const http_settings_route_t web_settings_routes[] = {
  {http_sett_authjson_url, web_auth, ARRAY_SIZE(web_auth)},
  {http_sett_apjson_url, web_ap, ARRAY_SIZE(web_ap)},
  {http_sett_nwjson_url, web_nw, ARRAY_SIZE(web_nw)},
  {http_sett_sysjson_url, web_sys, ARRAY_SIZE(web_sys)}
};

static bool http_setting_value(t_settings *patch, const http_setting_field_t *field, const char *encoded)
{
  char *dst = (char *)patch + field->span.offset;
  if (field->type == WEB_TEXT) {
    if (!http_form_value(dst, field->span.size, encoded)) return false;
    return (!*dst && field->maximum == 1) || strlen(dst) >= (size_t)field->minimum;
  }
  char value[16];
  if (!http_form_value(value, sizeof(value), encoded)) return false;
  if (field->type == WEB_BOOL) {
    if (strcmp(value, "true") && strcmp(value, "false")) return false;
    const bool enabled = !strcmp(value, "true");
    memcpy(dst, &enabled, sizeof(enabled));
    return true;
  }
  int number = 0;
  if (field->enum_value) {
    for (number = field->minimum; number <= field->maximum; ++number)
      if (!strcmp(value, field->enum_value(number))) break;
  } else {
    for (const char *p = value; *p; ++p) {
      if (*p < '0' || *p > '9') return false;
      number = number * 10 + (*p - '0');
      if (number > field->maximum) return false;
    }
  }
  if (number < field->minimum || number > field->maximum) return false;
  memcpy(dst, &number, sizeof(number));
  return true;
}

static esp_err_t http_settings_post(httpd_req_t *req)
{
  if (!http_led_map_authorized(req)) return http_post_reject(req, false);
  if (!req->content_len || req->content_len > 512) return http_post_reject(req, false);
  const http_settings_route_t *section = req->user_ctx;
  char *form = malloc(req->content_len + 1);
  t_settings *patch = calloc(1, sizeof(*patch));
  settings_field_span_t changed[3];
  size_t count = 0;
  unsigned seen = 0;
  esp_err_t err = ESP_ERR_NO_MEM;
  bool rebuilt = true;
  if (form && patch) {
    if (!http_read_form(req, form)) { free(form); free(patch); return ESP_FAIL; }
    err = ESP_ERR_INVALID_ARG;
    size_t i;
    for (char *cursor = form; cursor; ) {
      char *next = strchr(cursor, '&');
      if (next) *next++ = '\0';
      char *value = strchr(cursor, '=');
      if (!value) goto done;
      *value++ = '\0';
      for (i = 0; i < section->count && strcmp(cursor, section->fields[i].key); ++i) {}
      if (i == section->count || (seen & (1U << i)) ||
          !http_setting_value(patch, &section->fields[i], value)) goto done;
      seen |= 1U << i;
      changed[count++] = section->fields[i].span;
      cursor = next;
    }
    err = settings_commit_fields(patch, changed, count);
    /* A failed animator rebuild leaves the committed LED count unapplied:
     * report failure so the client knows a reboot is still required. */
    if (err == ESP_OK && section->fields == web_sys && (seen & 6U))
      rebuilt = led_animator_configuration_changed();
  }
done:
  free(form);
  free(patch);
  if (err == ESP_OK && !rebuilt)
    return httpd_resp_send_503(req);
  if (err == ESP_OK)
    return httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1);
  if (err == ESP_ERR_INVALID_ARG) {
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_send(req, NULL, 0);
  }
  return http_post_reject(req, true);
}

static bool mqtt_form_parse(char *form, mqtt_settings_t *cfg)
{
  const char *const keys[] = {"enabled", "profile", "host", "port", "base_topic", "username", "password", "client_id"};
  char *values[ARRAY_SIZE(keys)] = {0};
  char *cursor = form;
  while (cursor && *cursor) {
    char *next = strchr(cursor, '&');
    if (next) *next++ = '\0';
    char *value = strchr(cursor, '=');
    if (!value) return false;
    *value++ = '\0';
    unsigned slot = 0;
    while (slot < ARRAY_SIZE(keys) && strcmp(cursor, keys[slot])) ++slot;
    if (slot == ARRAY_SIZE(keys) || values[slot]) return false;
    values[slot] = value;
    cursor = next;
  }
  if (!values[0] || !values[1]) return false;
  if (!strcmp(values[0], "true")) cfg->enabled = true;
  else if (!strcmp(values[0], "false")) cfg->enabled = false;
  else return false;
  if (!strcmp(values[1], "custom")) cfg->profile = MQTT_PROFILE_CUSTOM;
  else if (!strcmp(values[1], "rocket")) cfg->profile = MQTT_PROFILE_ROCKET;
  else return false;
  mqtt_credentials_t *cred = &cfg->credentials;
  if (values[5] && !http_form_value(cred->username, sizeof(cred->username), values[5])) return false;
  if (values[6] && !http_form_value(cred->password, sizeof(cred->password), values[6])) return false;
  if (values[7] && !http_form_value(cfg->client_id, sizeof(cfg->client_id), values[7])) return false;
  if (cfg->profile == MQTT_PROFILE_ROCKET) return !values[2] && !values[3] && !values[4];
  if (values[2] && !http_form_value(cfg->host, sizeof(cfg->host), values[2])) return false;
  if (values[4] && !http_form_value(cfg->base_topic, sizeof(cfg->base_topic), values[4])) return false;
  if (values[3]) {
    unsigned port = 0;
    for (const char *p = values[3]; *p; ++p) {
      if (*p < '0' || *p > '9') return false;
      port = port * 10 + (unsigned)(*p - '0');
      if (port > 65535) return false;
    }
    if (!port) return false;
    cfg->port = port;
  }
  return true;
}

static esp_err_t http_mqtt_post(httpd_req_t *req)
{
  if (!http_led_map_authorized(req) || !req->content_len || req->content_len > 2048)
    return http_post_reject(req, false);
  char *form = malloc(req->content_len + 1);
  mqtt_settings_t *cfg = malloc(sizeof(*cfg));
  esp_err_t response = ESP_FAIL;
  if (form && cfg && http_read_form(req, form)) {
    esp_err_t err = mqtt_settings_read(cfg);
    if (err == ESP_OK && !mqtt_form_parse(form, cfg)) err = ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) err = mqtt_settings_write(cfg);
    if (err == ESP_OK) {
      mqtt_service_configured(cfg->enabled);
      response = httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok) - 1);
    } else if (err == ESP_ERR_INVALID_ARG) {
      httpd_resp_set_status(req, "400 Bad Request");
      response = httpd_resp_send(req, NULL, 0);
    } else response = httpd_resp_send_503(req);
  } else (void)httpd_resp_send_503(req);
  free(cfg);
  free(form);
  return response;
}

static esp_err_t mqtt_send_string(httpd_req_t *req, const char *value)
{
  char encoded[514];
  size_t n = 0;
  encoded[n++] = '"';
  while (*value) {
    if (*value == '"' || *value == '\\') encoded[n++] = '\\';
    encoded[n++] = *value++;
  }
  encoded[n++] = '"';
  return httpd_resp_send_chunk(req, encoded, n);
}

static esp_err_t http_mqtt_get(httpd_req_t *req)
{
  if (!http_led_map_authorized(req)) return httpd_resp_send_404(req);
  mqtt_settings_t *cfg = malloc(sizeof(*cfg));
  if (!cfg) return httpd_resp_send_503(req);
  if (mqtt_settings_read(cfg) != ESP_OK) { free(cfg); return httpd_resp_send_503(req); }
  char query[40], profile[8], device[24] = "unknown";
  bool rocket = cfg->profile == MQTT_PROFILE_ROCKET;
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
      httpd_query_key_value(query, "profile", profile, sizeof(profile)) == ESP_OK) {
    if (!strcmp(profile, "rocket")) rocket = true;
    else if (!strcmp(profile, "custom")) rocket = false;
    else { free(cfg); return httpd_resp_send_404(req); }
  }
  (void)mqtt_service_device_id(device);
  const mqtt_credentials_t *cred = &cfg->credentials;
  char prefix[235];
  int n = snprintf(prefix, sizeof(prefix), "{\"enabled\":%s,\"profile\":\"%s\",\"status\":\"%s\",\"error\":\"%s\","
                   "\"device_id\":\"%s\",\"password_set\":%s,\"port\":%u,\"username\":",
                   cfg->enabled ? "true" : "false", cfg->profile == MQTT_PROFILE_ROCKET ? "rocket" : "custom",
                   mqtt_service_status(), mqtt_service_error(), device, cred->password[0] ? "true" : "false", (unsigned)cfg->port);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t err = ESP_FAIL;
  if (n > 0 && (size_t)n < sizeof(prefix) && httpd_resp_send_chunk(req, prefix, n) == ESP_OK &&
      mqtt_send_string(req, cred->username) == ESP_OK &&
      httpd_resp_send_chunk(req, ",\"host\":", sizeof(",\"host\":") - 1) == ESP_OK &&
      mqtt_send_string(req, rocket ? "" : cfg->host) == ESP_OK &&
      httpd_resp_send_chunk(req, ",\"base_topic\":", sizeof(",\"base_topic\":") - 1) == ESP_OK &&
      mqtt_send_string(req, rocket ? "" : cfg->base_topic) == ESP_OK &&
      httpd_resp_send_chunk(req, ",\"client_id\":", sizeof(",\"client_id\":") - 1) == ESP_OK &&
      mqtt_send_string(req, cfg->client_id) == ESP_OK &&
      httpd_resp_send_chunk(req, "}", 1) == ESP_OK)
    err = httpd_resp_send_chunk(req, NULL, 0);
  free(cfg);
  return err;
}

static esp_err_t http_server_get_handler(httpd_req_t *req)
{
  const t_http_page_url *pg = req->user_ctx;
  const t_http_response_template *response;
  uint32_t ip;
  char host[HTTP_HOST_SIZE];
  size_t len = httpd_req_get_hdr_value_len(req, "Host");
  bool local_host = true;
  if (http_get_client_ip(req, &ip) != ESP_OK)
    return ESP_FAIL;
  if (len != 0)
  {
    local_host = false;
    if (len < sizeof(host) && httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK)
    {
      local_host = http_host_matches(host, CONFIG_DEFAULT_AP_IP);
      if (!local_host && wifi_manager_lock_sta_ip_string((TickType_t)10))
      {
        local_host = http_host_matches(host, wifi_manager_get_sta_ip_string());
        wifi_manager_unlock_sta_ip_string();
      }
    }
  }
  if (!local_host)
    return httpd_resp_send_template(req, HTTP_RESPONSE_REDIRECT, NULL, 0, http_redirect_url);
  /* Captive portal probes have no resource descriptor. */
  if (pg == NULL)
    return httpd_resp_send_404(req);
  if (!http_page_is_public(pg) && !http_session_touch(ip))
  {
    if (strstr(req->uri, ".html") != NULL)
      return httpd_resp_send_template(req, HTTP_RESPONSE_REDIRECT, NULL, 0, http_redirect_url);
    return httpd_resp_send_404(req);
  }
  if (pg->type == DEFF_HTTP_PAGE_TYPE_CMND)
    return http_get_command(req);
  response = http_get_response_template(pg->type);
  if (response == NULL || response->handler == NULL)
    return httpd_resp_send_404(req);
  return response->handler(req, pg);
}

/* URI routes are registered in http_app_register_uri_routes() */

/* Only call synchronous stop from a task other than the HTTP server task.
 * Wi-Fi manager owns service transitions; legacy asynchronous API remains. */
static esp_err_t http_app_finish_stop(void)
{
  esp_err_t err = httpd_stop(httpd_handle);
  if (err == ESP_OK)
  {
    http_udp_stop();
    http_session_clear();
    http_redirect_url = NULL;
    httpd_handle = NULL;
  }
  else
  {
    ESP_LOGE(TAG, "httpd_stop failed: %d", err);
  }
  taskENTER_CRITICAL();
  server_state = err == ESP_OK ? HTTP_STOPPED : HTTP_RUNNING;
  taskEXIT_CRITICAL();
  return err;
}

esp_err_t http_app_stop_sync(void)
{
  taskENTER_CRITICAL();
  if (server_state == HTTP_STOPPED)
  {
    taskEXIT_CRITICAL();
    return ESP_OK;
  }
  if (server_state != HTTP_RUNNING)
  {
    taskEXIT_CRITICAL();
    return ESP_ERR_INVALID_STATE;
  }
  server_state = HTTP_STOPPING;
  taskEXIT_CRITICAL();
  return http_app_finish_stop();
}

static void http_app_stop_task(void *arg)
{
  (void)arg;
  (void)http_app_finish_stop();
  vTaskDelete(NULL);
}

void http_app_stop(void)
{
  taskENTER_CRITICAL();
  if (server_state != HTTP_RUNNING)
  {
    taskEXIT_CRITICAL();
    return;
  }
  server_state = HTTP_STOPPING;
  taskEXIT_CRITICAL();
  if (xTaskCreate(http_app_stop_task, "http_app_stop_task", 2048, NULL,
                  CONFIG_WIFI_MANAGER_TASK_PRIORITY + 1, NULL) != pdPASS)
  {
    taskENTER_CRITICAL();
    server_state = HTTP_RUNNING;
    taskEXIT_CRITICAL();
    ESP_LOGE(TAG, "Cannot create HTTP stop task");
  }
}

//--------------------------------------------------------------------------------------------------
// Register all URI routes on the SDK httpd (exact-match routing, no wildcard support):
// - pages and resources from the main page table (GET)
// - captive portal detection probes (GET)
// - command endpoint (POST/DELETE)
//--------------------------------------------------------------------------------------------------
static esp_err_t http_app_register_uri_routes(void)
{
  esp_err_t err = ESP_OK;
  size_t i;
  httpd_uri_t route;

  /* GET: pages from the main table */
  for (i = 0; i < sizeof(http_def_page_urls) / sizeof(http_def_page_urls[0]); i++)
  {
    const t_http_page_url *pg = &http_def_page_urls[i];

    memset(&route, 0, sizeof(route));
    route.method = HTTP_GET;
    route.handler = http_server_get_handler;
    route.user_ctx = (void *)pg;
    /* the command endpoint is matched by the path prefix inside the handler */
    route.uri = (pg->type == DEFF_HTTP_PAGE_TYPE_CMND) ? http_run_path_url : pg->url;

    if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    {
      ESP_LOGE(TAG, "Failed to register GET route '%s': %s", route.uri, esp_err_to_name(err));
      return err;
    }
  }

  /* GET: captive portal detection probes (Android/iOS/macOS/Windows/Firefox) */
  for (i = 0; i < sizeof(http_captive_probe_urls) / sizeof(http_captive_probe_urls[0]); i++)
  {
    memset(&route, 0, sizeof(route));
    route.uri = http_captive_probe_urls[i];
    route.method = HTTP_GET;
    route.handler = http_server_get_handler;

    if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    {
      ESP_LOGE(TAG, "Failed to register probe route '%s': %s", route.uri, esp_err_to_name(err));
      return err;
    }
  }

  /* POST: login/logout/ota/dwnld command endpoint */
  memset(&route, 0, sizeof(route));
  route.uri = http_run_path_url;
  route.method = HTTP_POST;
  route.handler = http_server_post_handler;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
  {
    ESP_LOGE(TAG, "Failed to register POST route '%s': %s", route.uri, esp_err_to_name(err));
    return err;
  }

  /* DELETE: command endpoint (refreshes the logout timer) */
  memset(&route, 0, sizeof(route));
  route.uri = http_run_path_url;
  route.method = HTTP_DELETE;
  route.handler = http_server_delete_handler;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
  {
    ESP_LOGE(TAG, "Failed to register DELETE route '%s': %s", route.uri, esp_err_to_name(err));
    return err;
  }

  for (i = 0; i < HTTP_LED_MAP_ROUTE_COUNT; ++i)
  {
    err = httpd_register_uri_handler(httpd_handle, &http_led_map_routes[i]);
    if (err != ESP_OK)
    {
      ESP_LOGE(TAG, "Failed to register LED route '%s': %s",
               http_led_map_routes[i].uri, esp_err_to_name(err));
      return err;
    }
  }
  memset(&route, 0, sizeof(route));
  for (i = 0; i < ARRAY_SIZE(web_settings_routes); ++i)
  {
    route.uri = web_settings_routes[i].uri;
    route.method = HTTP_POST;
    route.handler = http_settings_post;
    route.user_ctx = (void *)&web_settings_routes[i];
    if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
      return err;
  }
  route.user_ctx = NULL;
  route.uri = CONFIG_WEBAPP_LOCATION "control.json";
  route.method = HTTP_POST;
  route.handler = http_control_post;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    return err;
  route.method = HTTP_GET;
  route.handler = http_control_get;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    return err;
  route.uri = CONFIG_WEBAPP_LOCATION "sett_mqtt.json";
  route.method = HTTP_POST;
  route.handler = http_mqtt_post;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    return err;
  route.method = HTTP_GET;
  route.handler = http_mqtt_get;
  if ((err = httpd_register_uri_handler(httpd_handle, &route)) != ESP_OK)
    return err;

  route.uri = "/discovery.json";
  route.handler = http_get_discovery;
  return httpd_register_uri_handler(httpd_handle, &route);
}

esp_err_t http_app_start_checked(bool lru_purge_enable, char *root_ip)
{
  esp_err_t err;
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  struct in_addr ip;
  int written;
  if (root_ip == NULL || inet_pton(AF_INET, root_ip, &ip) != 1)
  {
    ESP_LOGE(TAG, "Invalid root IPv4 address");
    return ESP_ERR_INVALID_ARG;
  }
  taskENTER_CRITICAL();
  if (server_state != HTTP_STOPPED)
  {
    taskEXIT_CRITICAL();
    return ESP_ERR_INVALID_STATE;
  }
  server_state = HTTP_STARTING;
  taskEXIT_CRITICAL();
  http_session_clear();
  written = snprintf(redirect_buffer, sizeof(redirect_buffer), "http://%s%s", root_ip,
                     sizeof(CONFIG_WEBAPP_LOCATION) == 2 ? "" : CONFIG_WEBAPP_LOCATION);
  if (written < 0 || (size_t)written >= sizeof(redirect_buffer))
    goto failed;
  http_redirect_url = redirect_buffer;
  /* One timer for the module lifetime. Old callbacks check the current
   * session deadline and cannot invalidate a newly refreshed session. */
  if (http_server_logout_timer == NULL)
  {
    http_server_logout_timer = xTimerCreate(NULL, pdMS_TO_TICKS(HTTP_SESSION_MS),
                                            pdFALSE, NULL, logout_timer_ap_cb);
    if (http_server_logout_timer == NULL)
      goto failed;
  }
  config.lru_purge_enable = lru_purge_enable;
  config.max_uri_handlers = ARRAY_SIZE(http_def_page_urls) + ARRAY_SIZE(http_captive_probe_urls) +
                            7 + HTTP_LED_MAP_ROUTE_COUNT + ARRAY_SIZE(web_settings_routes);
  err = httpd_start(&httpd_handle, &config);
  if (err != ESP_OK)
    goto failed;
  err = http_app_register_uri_routes();
  if (err != ESP_OK)
  {
    if (httpd_stop(httpd_handle) != ESP_OK)
    {
      /* Retain live handle for a subsequent stop retry. */
      taskENTER_CRITICAL();
      server_state = HTTP_RUNNING;
      taskEXIT_CRITICAL();
      ESP_LOGE(TAG, "Route registration and rollback failed");
      return err;
    }
    goto failed;
  }
  if (!http_udp_start())
    ESP_LOGW(TAG, "UDP receiver unavailable");
  taskENTER_CRITICAL();
  server_state = HTTP_RUNNING;
  taskEXIT_CRITICAL();
  return ESP_OK;

failed:
  ESP_LOGE(TAG, "HTTP server startup failed");
  httpd_handle = NULL;
  http_redirect_url = NULL;
  taskENTER_CRITICAL();
  server_state = HTTP_STOPPED;
  taskEXIT_CRITICAL();
  return ESP_FAIL;
}

void http_app_start(bool lru_purge_enable, char *root_ip)
{
  (void)http_app_start_checked(lru_purge_enable, root_ip);
}
