/*
 * http_app.c
 *
 *  Created on: Jul 2, 2021
 *      Author: exeland
 */
/*
Copyright (c) 2017-2020 Tony Pottier

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

@file http_app.c
@author Tony Pottier
@brief Defines all functions necessary for the HTTP server to run.

Contains the freeRTOS task for the HTTP listener and all necessary support
function to process requests, decode URLs, serve files, etc. etc.

@note http_server task cannot run without the wifi_manager task!
@see https://idyl.io
@see https://github.com/tonyp7/esp32-wifi-manager
*/
/* An HTTP GET handler */

#include <esp_wifi.h>
#include <esp_event.h>
// #include <esp_event_loop.h>
#include <esp_log.h>
#include <esp_system.h>
// #include <nvs_flash.h>
#include <sys/param.h>
#include <sys/socket.h>

#include <esp_http_server.h>
#include "../json_maker/json_maker.h"
#include "../wifi_manager/wifi_manager.h"
#include "../shell/shell.h"
#include "../settings/settings.h"
#include "../ota_http_updater/ota_http_updater.h"
#include "../storage_user/storage_user.h"

#include "urlencode.h"
#include "http_app.h"

#include "webfiles.h"

#define BUFFER_SIZE (0x2000)

#define DEFF_HTTP_PAGE_TYPE_GZIP_HTML (0x01)
#define DEFF_HTTP_PAGE_TYPE_GZIP_CSS  (0x02)
#define DEFF_HTTP_PAGE_TYPE_GZIP_JS   (0x03)
#define DEFF_HTTP_PAGE_TYPE_GZIP_JSON (0x04)
#define DEFF_HTTP_PAGE_TYPE_JSON      (0x05)
#define DEFF_HTTP_PAGE_TYPE_GZIP_LANG (0x06)
#define DEFF_HTTP_PAGE_TYPE_GZIP_ICO  (0x07)
#define DEFF_HTTP_PAGE_TYPE_CMND      (0x08)
#define DEFF_HTTP_PAGE_TYPE_STRG_FILE (0x09)

typedef struct {
  char*        page;   
  int          size;
} t_page_data;

typedef struct {
  const char*  url;
  int          type;
  void*        data;
} t_http_page_url;


typedef char *(t_fun_get_json_data)(void);

static const char *TAG="http_server";

/* @brief the HTTP server handle */
static httpd_handle_t httpd_handle = NULL;

/* function pointers to URI handlers that can be user made */
esp_err_t (*custom_get_httpd_uri_handler)(httpd_req_t *r) = NULL;
esp_err_t (*custom_post_httpd_uri_handler)(httpd_req_t *r) = NULL;

/* strings holding the URLs of the wifi manager */
char* http_redirect_url = NULL ;
const char http_root_url[] = CONFIG_WEBAPP_LOCATION;
const char http_main_url[] = CONFIG_WEBAPP_LOCATION "main.html";
const char http_info_url[] = CONFIG_WEBAPP_LOCATION "info.html";
const char http_settings_url[] = CONFIG_WEBAPP_LOCATION "settings.html";
const char http_upgrade_url[] = CONFIG_WEBAPP_LOCATION "upgrade.html";
const char http_logic1_url[] = CONFIG_WEBAPP_LOCATION "logic_1.html";
const char http_logic2_url[] = CONFIG_WEBAPP_LOCATION "logic_2.html";
const char http_logic3_url[] = CONFIG_WEBAPP_LOCATION "logic_3.html";
const char http_logic4_url[] = CONFIG_WEBAPP_LOCATION "logic_4.html";

const char http_css_url[] = CONFIG_WEBAPP_LOCATION "style.css";
const char http_relayjs_url[] = CONFIG_WEBAPP_LOCATION "js/relay.js";
const char http_settingsjs_url[] = CONFIG_WEBAPP_LOCATION "js/settings.js";
const char http_sitejs_url[] = CONFIG_WEBAPP_LOCATION "js/site.js";
const char http_upgradejs_url[] = CONFIG_WEBAPP_LOCATION "js/upgrade.js";
const char http_logic_1js_url[] = CONFIG_WEBAPP_LOCATION "js/logic_1.js";
const char http_logic_2js_url[] = CONFIG_WEBAPP_LOCATION "js/logic_2.js";
const char http_logic_3js_url[] = CONFIG_WEBAPP_LOCATION "js/logic_3.js";
const char http_logic_4js_url[] = CONFIG_WEBAPP_LOCATION "js/logic_4.js";
const char http_faviconico_url[] = CONFIG_WEBAPP_LOCATION "images/favicon.ico";
const char http_scanapjson_url[] = CONFIG_WEBAPP_LOCATION "scan_ap.json";
const char http_relaystatejson_url[] = CONFIG_WEBAPP_LOCATION "relay_state.json";
const char http_settingsjson_url[] = CONFIG_WEBAPP_LOCATION "settings.json";
const char http_settmenujson_url[] = CONFIG_WEBAPP_LOCATION "sett_menu.json";
const char http_settauthjson_url[] = CONFIG_WEBAPP_LOCATION "sett_auth.json";
const char http_settapjson_url[] = CONFIG_WEBAPP_LOCATION "sett_ap.json";
const char http_settnwjson_url[] = CONFIG_WEBAPP_LOCATION "sett_nw.json";
const char http_settprotojson_url[] = CONFIG_WEBAPP_LOCATION "sett_proto.json";
const char http_settmqttjson_url[] = CONFIG_WEBAPP_LOCATION "sett_mqtt.json";
const char http_settmdbjson_url[] =  CONFIG_WEBAPP_LOCATION "sett_mdb.json";
const char http_settntpjson_url[] =  CONFIG_WEBAPP_LOCATION "sett_ntp.json";
const char http_settlogicjson_url[] =  CONFIG_WEBAPP_LOCATION "sett_logic.json";
const char http_settsysjson_url[] = CONFIG_WEBAPP_LOCATION "sett_sys.json";
const char http_settastrojson_url[] = CONFIG_WEBAPP_LOCATION "sett_astro.json";
const char http_setttdrjson_url[] = CONFIG_WEBAPP_LOCATION "sett_tdr.json";
const char http_setttcrjson_url[] = CONFIG_WEBAPP_LOCATION "sett_tcr.json";
const char http_settiwdtjson_url[] = CONFIG_WEBAPP_LOCATION "sett_iwdt.json";
const char http_astrotmjson_url[] = CONFIG_WEBAPP_LOCATION "astro_tm_data.json";
const char http_defaultlang_url[] = CONFIG_WEBAPP_LOCATION "lang/default.lang";
const char http_logic1conf_url[] = CONFIG_WEBAPP_LOCATION "schedule.conf";
const char http_run_cmd_url[] = CONFIG_WEBAPP_LOCATION "run?cmd=";

//static char* http_ota_url = CONFIG_WEBAPP_LOCATION "run?cmd=ota";

/* all the pages */
// const char page_css[] = "style.css";
// const char page_main[] = "main.html";
// const char page_settings[] = "settings.html";
// const char page_info[] = "info.html";
// const char page_upgrade[] = "upgrade.html";
// const char page_pswd[] = "passwrd.html";
// const char page_measurements_js[] = "js/measurements.js";
// const char page_http_site_js[] = "js/site.js";
// const char page_http_upgrade_js[] = "js/upgrade.js";
// const char page_http_settings_js[] = "js/settings.js";
// const char page_http_measurements_json[] = "measurements.json";
// const char page_http_settings_json[] = "settings.json";
// const char page_http_defaultlang_url[] = "lang/default.lang";
// const char page_http_run_cmd_url[] = "run?cmd=";
// const char page_http_ota_url[] = "run?cmd=ota";

/* const httpd related values stored in ROM */
const static char http_200_hdr[] = "200 OK";
const static char http_302_hdr[] = "302 Found";
// const static char http_400_hdr[] = "400 Bad Request";
// const static char http_404_hdr[] = "404 Not Found";
// const static char http_500_hdr[] = "500 Internal Server Error";
const static char http_503_hdr[] = "503 Service Unavailable";
const static char http_location_hdr[] = "Location";
const static char http_content_type_html[] = "text/html";
const static char http_content_type_js[] = "text/javascript";
const static char http_content_type_css[] = "text/css";
const static char http_content_type_json[] = "application/json";
const static char http_content_type_text[] = "text/plain";
const static char http_content_type_image_xicon[] = "image/x-icon";
const static char http_cache_control_hdr[] = "Cache-Control";
const static char http_content_encodin_hdr[] ="Content-Encoding";
const static char http_content_encodin_gzip[] = "gzip";
const static char http_cache_control_no_cache[] = "no-store, no-cache, must-revalidate, max-age=0";
const static char http_cache_control_cache[] = "public, max-age=31536000";
const static char http_pragma_hdr[] = "Pragma";
const static char http_pragma_no_cache[] = "no-cache";
const static char http_pragma_ok[] = "OK";
const static char http_pragma_error[] = "Error";
const static char http_load_succes[] = "File uploaded successfully - reboot in 5s!";


#define _PAGE_DATA(_pg)       page_data_##_pg
#define INIT_PAGE_DATA(_pg)   t_page_data _PAGE_DATA(_pg) = {.page = (void*) _pg,.size = sizeof(_pg)}
#define DEFF_PAGE_URL(_url, _type, _data) {.url=(_url),.type=(_type),.data=(void*)(_data)}

INIT_PAGE_DATA(loginhtml);
INIT_PAGE_DATA(mainhtml);
INIT_PAGE_DATA(settingshtml);
INIT_PAGE_DATA(infohtml);
INIT_PAGE_DATA(upgradehtml);
INIT_PAGE_DATA(logic_1html);
INIT_PAGE_DATA(logic_2html);
INIT_PAGE_DATA(logic_3html);
INIT_PAGE_DATA(logic_4html);
INIT_PAGE_DATA(stylecss);
INIT_PAGE_DATA(relayjs);
INIT_PAGE_DATA(settingsjs);
INIT_PAGE_DATA(sitejs);
INIT_PAGE_DATA(logic_1js);
INIT_PAGE_DATA(logic_2js);
INIT_PAGE_DATA(logic_3js);
INIT_PAGE_DATA(logic_4js);
INIT_PAGE_DATA(upgradejs);
INIT_PAGE_DATA(faviconico);
INIT_PAGE_DATA(sett_menujson);

// t_page_data page_data_loginhtml = {.page = (void*) loginhtml,       .size = sizeof(loginhtml)};
// t_page_data page_data_loginhtml = {.page = (void*) mainhtml,        .size = sizeof(mainhtml)};
const t_http_page_url http_def_page_urls[] = {
  DEFF_PAGE_URL(http_root_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(loginhtml)),
  DEFF_PAGE_URL(http_main_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(mainhtml)),
  DEFF_PAGE_URL(http_settings_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(settingshtml)),
  DEFF_PAGE_URL(http_info_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(infohtml)),
  DEFF_PAGE_URL(http_upgrade_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(upgradehtml)),
  DEFF_PAGE_URL(http_logic1_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(logic_1html)),
  DEFF_PAGE_URL(http_logic2_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(logic_2html)),
  DEFF_PAGE_URL(http_logic3_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(logic_3html)),
  DEFF_PAGE_URL(http_logic4_url, DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(logic_4html)),
  DEFF_PAGE_URL(http_css_url, DEFF_HTTP_PAGE_TYPE_GZIP_CSS, &_PAGE_DATA(stylecss)),
  DEFF_PAGE_URL(http_sitejs_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(sitejs)),
  DEFF_PAGE_URL(http_settingsjs_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(settingsjs)),
  DEFF_PAGE_URL(http_relayjs_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(relayjs)),
  DEFF_PAGE_URL(http_upgradejs_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(upgradejs)),
  DEFF_PAGE_URL(http_logic_1js_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(logic_1js)),
  DEFF_PAGE_URL(http_logic_2js_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(logic_2js)),
  DEFF_PAGE_URL(http_logic_3js_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(logic_3js)),
  DEFF_PAGE_URL(http_logic_4js_url, DEFF_HTTP_PAGE_TYPE_GZIP_JS, &_PAGE_DATA(logic_4js)),
  DEFF_PAGE_URL(http_settmenujson_url, DEFF_HTTP_PAGE_TYPE_GZIP_JSON, &_PAGE_DATA(sett_menujson)),
  DEFF_PAGE_URL(http_faviconico_url, DEFF_HTTP_PAGE_TYPE_GZIP_ICO, &_PAGE_DATA(faviconico)),
  DEFF_PAGE_URL(http_scanapjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_scan_ap),
  DEFF_PAGE_URL(http_relaystatejson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_relay_logic_json_data),
  DEFF_PAGE_URL(http_settauthjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_auth_json_data),
  DEFF_PAGE_URL(http_settapjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_ap_json_data),
  DEFF_PAGE_URL(http_settnwjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_nw_json_data),
  DEFF_PAGE_URL(http_settprotojson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_proto_json_data),
  DEFF_PAGE_URL(http_settntpjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_ntp_json_data),
  DEFF_PAGE_URL(http_settmqttjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_mqtt_json_data),
  DEFF_PAGE_URL(http_settmdbjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_mdb_json_data),
  DEFF_PAGE_URL(http_settlogicjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_logic_json_data),
  DEFF_PAGE_URL(http_settsysjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_sys_json_data),
  DEFF_PAGE_URL(http_settastrojson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_logic_astro_json_data),
  DEFF_PAGE_URL(http_setttdrjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_logic_tdr_json_data),
  DEFF_PAGE_URL(http_setttcrjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_logic_tcr_json_data),
  DEFF_PAGE_URL(http_settiwdtjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_sett_logic_iwdt_json_data),
  DEFF_PAGE_URL(http_astrotmjson_url, DEFF_HTTP_PAGE_TYPE_JSON, &get_astro_tm_data),
  DEFF_PAGE_URL(http_logic1conf_url, DEFF_HTTP_PAGE_TYPE_STRG_FILE, NULL),
  DEFF_PAGE_URL(http_run_cmd_url, DEFF_HTTP_PAGE_TYPE_CMND, NULL),
  DEFF_PAGE_URL(http_defaultlang_url, DEFF_HTTP_PAGE_TYPE_GZIP_LANG, NULL)
};

const t_http_page_url http_login_page_urls[] = {
  DEFF_PAGE_URL(http_root_url,        DEFF_HTTP_PAGE_TYPE_GZIP_HTML, &_PAGE_DATA(loginhtml)),
  DEFF_PAGE_URL(http_css_url,         DEFF_HTTP_PAGE_TYPE_GZIP_CSS,  &_PAGE_DATA(stylecss)),
  DEFF_PAGE_URL(http_sitejs_url,      DEFF_HTTP_PAGE_TYPE_GZIP_JS,   &_PAGE_DATA(sitejs)),
  DEFF_PAGE_URL(http_faviconico_url,  DEFF_HTTP_PAGE_TYPE_GZIP_ICO,  &_PAGE_DATA(faviconico)),
  DEFF_PAGE_URL(http_defaultlang_url, DEFF_HTTP_PAGE_TYPE_GZIP_LANG, (void*) NULL),
};


TimerHandle_t http_server_logout_timer = NULL;
static uint32_t login_ip_u32 = 0;

extern void app_reboot(void);

static bool check_login(char* pswd){
  t_settings* sett = settings_get();
  return (strcmp(sett->auth.pswd, pswd) == 0);
}

void logout_timer_ap_cb(TimerHandle_t xTimer)
{
  /* stop the timer */
  xTimerStop(xTimer, (TickType_t)0);
  if(login_ip_u32 != 0){
    ESP_LOGI(TAG, "logout by timer");
    login_ip_u32 = 0;
  }

}

esp_err_t http_app_set_handler_hook( httpd_method_t method,  esp_err_t (*handler)(httpd_req_t *r)  ){

    if(method == HTTP_GET){
        custom_get_httpd_uri_handler = handler;
        return ESP_OK;
    }
    else if(method == HTTP_POST){
        custom_post_httpd_uri_handler = handler;
        return ESP_OK;
    }
    else{
        return ESP_ERR_INVALID_ARG;
    }

}


static esp_err_t httpd_resp_send_message(httpd_req_t *req, const char* p, size_t len)
{
  httpd_resp_set_status(req, http_200_hdr);
  httpd_resp_set_type(req, http_content_type_text);
  httpd_resp_send(req, p, len);
  return ESP_OK;
}

// static void httpd_resp_send_404(httpd_req_t *req)
// {
//   httpd_resp_set_status(req, http_404_hdr);
//    httpd_resp_send(req, http_pragma_error, sizeof(http_pragma_error));
// }

// static void httpd_resp_send_500(httpd_req_t *req)
// {
//   httpd_resp_set_status(req, http_500_hdr);
//    httpd_resp_send(req, http_pragma_error, sizeof(http_pragma_error));
// }

static esp_err_t httpd_resp_send_503(httpd_req_t *req)
{
  httpd_resp_set_status(req, http_503_hdr);
  httpd_resp_send(req, http_pragma_error, sizeof(http_pragma_error));
  return ESP_OK;
}

void get_json_lang(const char* lang[], size_t * sz){
  t_settings* set = settings_get();
  if(set->lang == SETTINGS_LANG_EN){
    ESP_LOGI(TAG, "English language");
    *lang = enlang;
    *sz = sizeof(enlang);
  }
  else {
    ESP_LOGI(TAG, "Russian language");
    *lang = rulang;
    *sz = sizeof(rulang);
  }
}


static void httpd_resp_send_redirect(httpd_req_t *req, const char* http_redirect_url){
  /* Captive Portal functionality */
  /* 302 Redirect to IP of the access point */
  ESP_LOGI(TAG, "Redirect to url: %s",http_redirect_url);
  httpd_resp_set_status(req, http_302_hdr);
  httpd_resp_set_hdr(req, http_location_hdr, http_redirect_url);
  httpd_resp_send(req, NULL, 0);
}

static esp_err_t httpd_resp_send_gzip_html(httpd_req_t *req, const char *p, size_t len) {
    httpd_resp_set_status(req, http_200_hdr);
    httpd_resp_set_type(req, http_content_type_html);
    httpd_resp_set_hdr(req, http_content_encodin_hdr, http_content_encodin_gzip);
    httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_cache);
    httpd_resp_send(req, p, len);
    return ESP_OK;
}

static esp_err_t httpd_resp_send_gzip_js(httpd_req_t *req, const char* p, size_t len){
  httpd_resp_set_status(req, http_200_hdr);
  httpd_resp_set_type(req, http_content_type_js);
  httpd_resp_set_hdr(req, http_content_encodin_hdr, http_content_encodin_gzip);
  httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_cache);
  httpd_resp_send(req, p, len);
  return ESP_OK;
}

static esp_err_t httpd_resp_send_gzip_css(httpd_req_t *req, const char* p, size_t len){
  httpd_resp_set_status(req, http_200_hdr);
  httpd_resp_set_type(req, http_content_type_css);
  httpd_resp_set_hdr(req, http_content_encodin_hdr, http_content_encodin_gzip);
  httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_cache);
  httpd_resp_send(req, p, len);
  return ESP_OK;
}

static esp_err_t httpd_resp_send_json(httpd_req_t *req, const char* p, size_t len){
  httpd_resp_set_status(req, http_200_hdr);
  httpd_resp_set_type(req, http_content_type_json);
  httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_no_cache);
  httpd_resp_set_hdr(req, http_pragma_hdr, http_pragma_no_cache);
  httpd_resp_send(req, p, len);
  return ESP_OK;
}

static esp_err_t httpd_resp_send_gzip_json(httpd_req_t *req, const char* p, size_t len){
    httpd_resp_set_status(req, http_200_hdr);
    httpd_resp_set_type(req, http_content_type_json);
    httpd_resp_set_hdr(req, http_content_encodin_hdr, http_content_encodin_gzip);
    httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_cache);
    httpd_resp_send(req, p, len);
    return ESP_OK;
}

static esp_err_t httpd_resp_send_gzip_ico(httpd_req_t *req, const char* p, size_t len){
    httpd_resp_set_status(req, http_200_hdr);
    httpd_resp_set_type(req, http_content_type_image_xicon);
    httpd_resp_set_hdr(req, http_content_encodin_hdr, http_content_encodin_gzip);
    httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_cache);
    httpd_resp_send(req, p, len);
    return ESP_OK;
}

static esp_err_t httpd_resp_send_lang(httpd_req_t *req){
  const char *str_lang_json;
  size_t json_sz;
  get_json_lang(&str_lang_json, &json_sz);

  if (str_lang_json) {
    ESP_LOGI(TAG, "Serving page /default.lang");
    httpd_resp_send_gzip_json(req, str_lang_json, json_sz);
  } else {
    httpd_resp_send_503(req);
    // httpd_resp_set_status(req, http_503_hdr);
    // httpd_resp_send(req, NULL, 0);
    ESP_LOGE(TAG, "http_server_netconn_serve: GET /status.json failed to obtain mutex");
  }
  return ESP_OK;
}


static esp_err_t http_server_fw_download(httpd_req_t *req){
  esp_err_t ret = ESP_FAIL;
  size_t data_read;
  int remaining = req->content_len;
  int binary_file_length = 0;
  ESP_LOGI(TAG, "File size : %d bytes", remaining);

  char *buf = (char *)malloc(BUFFER_SIZE);
  if (buf == NULL)
  {
    ESP_LOGE(TAG, "Could not allocate memory!");
    httpd_resp_send_500(req);
    goto Exit;
  }

  ota_http_updater_start();


  ESP_LOGI(TAG, "Receiving file : ...");

  while (remaining > 0)
  {
    ESP_LOGI(TAG, "Remaining size : %d", remaining);
    if ((data_read = httpd_req_recv(req, buf, MIN(remaining, BUFFER_SIZE))) <= 0)
    {
      if (data_read == HTTPD_SOCK_ERR_TIMEOUT)
      {
        /* Retry if timeout occurred */
        continue;
      }

      ESP_LOGE(TAG, "File reception failed!");
      /* Respond with 500 Internal Server Error */
      httpd_resp_send_500(req);
      goto Exit;
    }

    if (ota_http_updater_write(buf, data_read) != ESP_OK)
    {
      /* Respond with 500 Internal Server Error */
      ESP_LOGE(TAG, "File reception failed!");
      httpd_resp_send_500(req);
      goto Exit;
    }

    binary_file_length += data_read;
    ESP_LOGD(TAG, "Written image length %d", binary_file_length);

    /* Keep track of remaining size of
     * the file left to be uploaded */
    remaining -= data_read;
  }

  ESP_LOGI(TAG, "Total Write binary data length: %d", binary_file_length);

  ota_http_updater_stop();
  httpd_resp_send_message(req, http_load_succes, sizeof(http_load_succes));
  vTaskDelay(5000 / portTICK_PERIOD_MS);
  ESP_LOGI(TAG, "Restart");
  app_reboot();
  ret = ESP_OK;

Exit:
  if (buf != NULL)
  {
    free(buf);
  }
  return ret;
}

static esp_err_t http_server_file_download(httpd_req_t *req, char* file_name){
  char f_name_path[32];
  esp_err_t ret = ESP_FAIL;
  FILE *f = NULL;
  size_t data_read;
  int remaining = req->content_len;
  int binary_file_length = 0;
  ESP_LOGI(TAG, "File size : %d bytes", remaining);

  char *buf = (char *)malloc(BUFFER_SIZE);
  if (buf == NULL)
  {
    ESP_LOGE(TAG, "Could not allocate memory!");
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not allocate memory!");
    goto Exit;
  }
  
  memset(f_name_path, 0, 32);
  strncpy(f_name_path, strg_general_path, 32);
  strcat(f_name_path, file_name);

  ESP_LOGI(TAG,"write file: %s", f_name_path);

  // create/open save to file
  f = fopen(f_name_path, "w");
  if (f == NULL)
  {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not creat file!");
    goto Exit;
  }

  ESP_LOGI(TAG, "File created. Receiving file : ...");

  while (remaining > 0)
  {
    ESP_LOGI(TAG, "Remaining size : %d", remaining);
    if ((data_read = httpd_req_recv(req, buf, MIN(remaining, BUFFER_SIZE))) <= 0)
    {
      if (data_read == HTTPD_SOCK_ERR_TIMEOUT)
      {
        /* Retry if timeout occurred */
        continue;
      }

      ESP_LOGE(TAG, "File reception failed!");
      /* Respond with 500 Internal Server Error */
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "File reception failed!");
      goto Exit;
    }

    if (fwrite(buf, 1, data_read, f) < data_read){
      /* Respond with 500 Internal Server Error */
      ESP_LOGE(TAG, "Error to write file!");
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Error to write file!");
      goto Exit;
    }

    binary_file_length += data_read;
    ESP_LOGD(TAG, "Written image length %d", binary_file_length);

    /* Keep track of remaining size of
     * the file left to be uploaded */
    remaining -= data_read;
  }

  ESP_LOGI(TAG, "Total data length: %d", binary_file_length);
  ret = ESP_OK;

Exit:
  if(f != NULL){
    fclose(f);
  }
  
  if (buf != NULL)
  {
    free(buf);
  }
  return ret;
}

#define IS_FILE_EXT(filename, ext) \
    (strcasecmp(&filename[strlen(filename) - sizeof(ext) + 1], ext) == 0)

static esp_err_t http_server_file_get(httpd_req_t *req, char* file_name){
  esp_err_t ret = ESP_FAIL;
  char f_name_path[32];
  char *buf = NULL;
  FILE *f = NULL;
  size_t data_read;
  int remaining;
  int send_file_len = 0;

  // open file for reading
  memset(f_name_path, 0, 32);
  strncpy(f_name_path, strg_general_path, 32);
  strcat(f_name_path, file_name);

  f = fopen(f_name_path, "r");
  if (f == NULL)
  {
    ESP_LOGE(TAG, "file %s not found", f_name_path);
    goto Exit;
  }
  
  ESP_LOGI(TAG,"read file: %s", f_name_path);
  // Получаем размер файла
  struct stat st;
  fstat(fileno(f), &st);
  remaining = st.st_size;
  ESP_LOGI(TAG, "File open, size: %d. Send file : ...", remaining);

  buf = (char *)malloc(BUFFER_SIZE);
  if (buf == NULL)
  {
    ESP_LOGE(TAG, "Could not allocate memory!");
    goto Exit;
  }
 
  // Устанавливаем заголовки ответа
  // httpd_resp_set_type(req, "application/octet-stream");

  if (IS_FILE_EXT(file_name, ".pdf"))
  {
    ESP_LOGI(TAG,"file type pdf");
    httpd_resp_set_type(req, "application/pdf");
  }
  else if (IS_FILE_EXT(file_name, ".html"))
  {
    ESP_LOGI(TAG,"file type html");
    httpd_resp_set_type(req, "text/html");
  }
  else if (IS_FILE_EXT(file_name, ".jpeg"))
  {
    ESP_LOGI(TAG,"file type jpeg");
    httpd_resp_set_type(req, "image/jpeg");
  }
  else if (IS_FILE_EXT(file_name, ".ico"))
  {
     ESP_LOGI(TAG,"file type ico");
    httpd_resp_set_type(req, "image/x-icon");
  }
  else
  {
    /* This is a limited set only */
    /* For any other type always set as plain text */
    ESP_LOGI(TAG,"other file type");
    httpd_resp_set_type(req, "text/plain");
  }

  // httpd_resp_set_hdr(req, "Content-Disposition\", \"attachment; filename=\"%s\"", file_name);

  // httpd_resp_send_chunk(req, "HTTP/1.1 200 OK\r\n", strlen("HTTP/1.1 200 OK\r\n"));
  // httpd_resp_send_chunk(req, "Transfer-Encoding: chunked\r\n\r\n", strlen("Transfer-Encoding: chunked\r\n\r\n"));
  while (remaining > 0){
    ESP_LOGI(TAG, "Remaining size : %d", remaining);
    data_read = fread(buf, 1, BUFFER_SIZE, f);
    if (data_read <= 0){
      ESP_LOGE(TAG, "File read failed!");
      goto Exit;
    }

    /* Send the buffer contents as HTTP response chunk */
    if (httpd_resp_send_chunk(req, buf, data_read) != ESP_OK) {
      ESP_LOGE(TAG, "File send chunk failed!");
      goto Exit;
    }

    send_file_len += data_read;
    ESP_LOGD(TAG, "Reading file length %d", send_file_len);

    /* Keep track of remaining size of
     * the file left to be uploaded */
    remaining -= data_read;
  }

  ESP_LOGI(TAG, "Total data length: %d", send_file_len);
  ret = ESP_OK;

Exit:
  if(f != NULL){
    fclose(f);
  }
  
  if (buf != NULL)
  {
    free(buf);
  }

  httpd_resp_send_chunk(req, NULL, 0);

  if(ret != ESP_OK){
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "File reading Error");
  }

  return ret;
}

static esp_err_t http_server_swich_get_req(httpd_req_t *req, const t_http_page_url *pgs_tab, int cnt){
  esp_err_t ret = ESP_FAIL;
  size_t i = 0;

  ESP_LOGI(TAG, "Serve page: %s", req->uri);

  do
    {
      const t_http_page_url *pg = &pgs_tab[i];
      if (strcmp(req->uri, pg->url) == 0) {
        switch (pg->type)
        {
        case DEFF_HTTP_PAGE_TYPE_GZIP_HTML:
          {
            t_page_data* p = (t_page_data*) pg->data;
            ret = httpd_resp_send_gzip_html(req, p->page, p->size);
            break;
          }
        case DEFF_HTTP_PAGE_TYPE_GZIP_JS:
        {
          t_page_data* p = (t_page_data*) pg->data;
          ret = httpd_resp_send_gzip_js(req, p->page, p->size);
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_GZIP_CSS:
        {
          t_page_data* p = (t_page_data*) pg->data;
          ret = httpd_resp_send_gzip_css(req, p->page, p->size);
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_GZIP_JSON:
        {
          t_page_data* p = (t_page_data*) pg->data;
          ret = httpd_resp_send_gzip_json(req, p->page,  p->size);
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_GZIP_ICO:
        {
          t_page_data* p = (t_page_data*) pg->data;
          ret = httpd_resp_send_gzip_ico(req, p->page,  p->size);
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_JSON:
        {
          if (lock_json_buffer((TickType_t)10)){
            t_fun_get_json_data* get_json = (t_fun_get_json_data*) pg->data;
            char *str_json = get_json();
            httpd_resp_send_json(req, str_json, strlen(str_json));
            unlock_json_buffer();
          }
          else {
            httpd_resp_send_503(req);
            ESP_LOGE(TAG, "http_server_netconn_serve: GET /status.json failed to obtain mutex");  
          }
          ret = ESP_OK;
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_GZIP_LANG:{
          ret = httpd_resp_send_lang(req);
          break;
        }

        case DEFF_HTTP_PAGE_TYPE_STRG_FILE:{
          char file_name[128];
          strncpy(file_name, &pg->url[1], 128);
          ret = http_server_file_get(req, file_name);
          break;
        }

        default:
          break;
        }
      }
      else if (strstr(req->uri, http_run_cmd_url) == req->uri) {
        if(pg->type == DEFF_HTTP_PAGE_TYPE_CMND){
          char *cmnd;
          char line[64];
          url_decode(line, req->uri);
          cmnd = &line[9];
          ESP_LOGI(TAG, "Serving command url: %s", cmnd);
          
          if (lock_shell((TickType_t)10))
          {
            if (shell_req(cmnd, NULL, 0))
            {
              httpd_resp_send_message(req, http_pragma_ok, strlen(http_pragma_ok));
            }
            else
            {
              httpd_resp_send_404(req);
            }
            unlock_shell();
          }
          else
          {
            httpd_resp_send_503(req);
            ESP_LOGE(TAG, "http_server_netconn_serve: GET /status.json failed to obtain mutex");
          }

          ret = ESP_OK;
          break;
        }
      }

      i++;
    } while ((i < cnt) && (ret != ESP_OK));

    return ret;
}

static esp_err_t http_server_delete_handler(httpd_req_t *req){

  ESP_LOGI(TAG, "DELETE %s", req->uri);
  
  xTimerStart(http_server_logout_timer, (TickType_t)0);

    /* DELETE /connect.json */
//    if(strcmp(req->uri, http_connect_url) == 0){
////        wifi_manager_disconnect_async();
//
//        httpd_resp_set_status(req, http_200_hdr);
//        httpd_resp_set_type(req, http_content_type_json);
//        httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_no_cache);
//        httpd_resp_set_hdr(req, http_pragma_hdr, http_pragma_no_cache);
//        httpd_resp_send(req, NULL, 0);
//    }
//    if(strcmp(req->uri, http_connect_url) == 0){
//
//    }
//    else{
    httpd_resp_send_404(req);
//    }

    return ESP_OK;
}

static esp_err_t http_server_post_handler(httpd_req_t *req)
{

  esp_err_t ret = ESP_OK;
  int sockfd = httpd_req_to_sockfd(req);
  struct sockaddr_in6 addr;   // esp_http_server uses IPv6 addressing
  socklen_t addr_size = sizeof(addr);
  
  ESP_LOGI(TAG, "POST %s", req->uri);
  
  if (getpeername(sockfd, (struct sockaddr *) &addr, &addr_size) < 0) {
    ESP_LOGE(TAG, "Error getting client IP");
    return ESP_FAIL;
  }

  // Convert to IPv6 string
  // inet_ntop(AF_INET, &addr.sin6_addr.un.u32_addr[3], ipstr, sizeof(ipstr));
  ESP_LOGI(TAG, "Conected client: socket %d, ip: %d.%d.%d.%d:%d",
           sockfd,
           addr.sin6_addr.un.u8_addr[12],
           addr.sin6_addr.un.u8_addr[13],
           addr.sin6_addr.un.u8_addr[14],
           addr.sin6_addr.un.u8_addr[15],
           addr.sin6_port);

  //    /* POST /connect.json */
  //    if(strcmp(req->uri, http_connect_url) == 0){
  //
  //
  //        /* buffers for the headers */
  //        size_t ssid_len = 0, password_len = 0;
  //        char *ssid = NULL, *password = NULL;
  //
  //        /* len of values provided */
  //        ssid_len = httpd_req_get_hdr_value_len(req, "X-Custom-ssid");
  //        password_len = httpd_req_get_hdr_value_len(req, "X-Custom-pwd");
  //
  //
  //        if(ssid_len && ssid_len <= 32 && password_len && password_len <= 64){
  //
  //            /* get the actual value of the headers */
  //            ssid = malloc(sizeof(char) * (ssid_len + 1));
  //            password = malloc(sizeof(char) * (password_len + 1));
  //            httpd_req_get_hdr_value_str(req, "X-Custom-ssid", ssid, ssid_len+1);
  //            httpd_req_get_hdr_value_str(req, "X-Custom-pwd", password, password_len+1);
  //
  //            wifi_config_t* config;
  //          config = wifi_manager_get_wifi_sta_config();
  //            memset(config, 0x00, sizeof(wifi_config_t));
  //            memcpy(config->sta.ssid, ssid, ssid_len);
  //            memcpy(config->sta.password, password, password_len);
  //            ESP_LOGI(TAG, "ssid: %s, password: %s", ssid, password);
  //            ESP_LOGD(TAG, "http_server_post_handler: wifi_manager_connect_async() call");
  //            wifi_manager_connect_async();
  //
  //            /* free memory */
  //            free(ssid);
  //            free(password);
  //
  //            httpd_resp_set_status(req, http_200_hdr);
  //            httpd_resp_set_type(req, http_content_type_json);
  //            httpd_resp_set_hdr(req, http_cache_control_hdr, http_cache_control_no_cache);
  //            httpd_resp_set_hdr(req, http_pragma_hdr, http_pragma_no_cache);
  //            httpd_resp_send(req, NULL, 0);
  //
  //        }
  //        else{
  //            /* bad request the authentification header is not complete/not the correct format */
  //            httpd_resp_set_status(req, http_400_hdr);
  //            httpd_resp_send(req, NULL, 0);
  //        }
  if ((strstr(req->uri, http_run_cmd_url) == req->uri))
  {
    const char *cmnd = &req->uri[9];

    if (login_ip_u32 == addr.sin6_addr.un.u32_addr[3])
    {

      xTimerStart(http_server_logout_timer, (TickType_t)0);
      if (strstr(cmnd, "pswd") == cmnd) {
        char line[64];
        url_decode(line, &cmnd[7]);
        ESP_LOGI(TAG, "Pass: %s", line);
        if (check_login(line)) {
          httpd_resp_send_message(req, http_pragma_ok, strlen(http_pragma_ok));
          ESP_LOGI(TAG, "Success entered");
        }
        else
        {
          login_ip_u32 = 0;
          httpd_resp_send_404(req);
        }
      }
      else if (strstr(cmnd, "logout") == cmnd)
      {
        login_ip_u32 = 0;
        httpd_resp_send_message(req, http_pragma_ok, strlen(http_pragma_ok));
        ESP_LOGI(TAG, "Logout");
      }
      else if (strstr(cmnd, "ota") == cmnd)
      {
        ret =  http_server_fw_download(req);
      }
      else if (strstr(cmnd, "dwnld") == cmnd){
        char f_name[64];
        url_decode(f_name, &cmnd[8]);
        ESP_LOGI(TAG, "Download file name in url: %s", f_name);
        ret = http_server_file_download(req, f_name);
      }
    }
    else if(login_ip_u32 == 0){
      if (strstr(cmnd, "pswd") == cmnd)
      {
        char line[64];
        url_decode(line, &cmnd[7]);
        ESP_LOGI(TAG, "Pass: %s", line);
        if (check_login(line))
        {
          login_ip_u32 = addr.sin6_addr.un.u32_addr[3];
          httpd_resp_send_message(req, http_pragma_ok, sizeof(http_pragma_ok));
          ESP_LOGI(TAG, "Success entered");
        }
        else
        {
          httpd_resp_send_404(req);
        }
      }
      else
      {
        /* Respond with 503 Internal Server Error */
        ESP_LOGE(TAG, "Login page: only \"pswd\" cmnd!");
        httpd_resp_send_503(req);
      }
    }
  }
  else
  {
    if (custom_post_httpd_uri_handler == NULL)
    {
      httpd_resp_send_404(req);
    }
    else
    {

      /* if there's a hook, run it */
      ret = (*custom_post_httpd_uri_handler)(req);
    }
  }

  return ret;
}

static esp_err_t http_server_get_handler(httpd_req_t *req){

  char *host = NULL;
  size_t buf_len;
  esp_err_t ret = ESP_OK;
  int sockfd = httpd_req_to_sockfd(req);
  struct sockaddr_in6 addr;   // esp_http_server uses IPv6 addressing
  socklen_t addr_size = sizeof(addr);
  

  ESP_LOGI(TAG, "GET %s", req->uri);
  
  if (getpeername(sockfd, (struct sockaddr *) &addr, &addr_size) < 0) {
    ESP_LOGE(TAG, "Error getting client IP");
    return ESP_FAIL;
  }

  // Convert to IPv6 string
  // inet_ntop(AF_INET, &addr.sin6_addr.un.u32_addr[3], ipstr, sizeof(ipstr));
  ESP_LOGI(TAG, "Conected client: socket %d, ip: %d.%d.%d.%d:%d",
           sockfd,
           addr.sin6_addr.un.u8_addr[12],
           addr.sin6_addr.un.u8_addr[13],
           addr.sin6_addr.un.u8_addr[14],
           addr.sin6_addr.un.u8_addr[15],
           addr.sin6_port);

  /* Get header value string length and allocate memory for length + 1,
   * extra byte for null termination */
  buf_len = httpd_req_get_hdr_value_len(req, "Host") + 1;
  if (buf_len > 1) {
    host = malloc(buf_len);
    if (httpd_req_get_hdr_value_str(req, "Host", host, buf_len) != ESP_OK) {
      /* if something is wrong we just 0 the whole memory */
      memset(host, 0x00, buf_len);
    }
  }

  /* determine if Host is from the STA IP address */
  wifi_manager_lock_sta_ip_string(portMAX_DELAY);
  bool access_from_sta_ip = host != NULL ? strstr(host, wifi_manager_get_sta_ip_string()) : false;
  wifi_manager_unlock_sta_ip_string();

  if ((host != NULL && !strstr(host, CONFIG_DEFAULT_AP_IP)
      && !access_from_sta_ip)) {
    httpd_resp_send_redirect(req, http_redirect_url);
  }
  else if(login_ip_u32 == addr.sin6_addr.un.u32_addr[3]){
    xTimerStart(http_server_logout_timer, (TickType_t)0);
    if(http_server_swich_get_req(req, http_def_page_urls, sizeof(http_def_page_urls) / sizeof(t_http_page_url)) != ESP_OK){
      ESP_LOGI(TAG, "Rejected url: %s", req->uri);
      if (custom_get_httpd_uri_handler == NULL)
      {
        httpd_resp_send_404(req);
      }
      else
      {
        /* if there's a hook, run it */
        ret = (*custom_get_httpd_uri_handler)(req);
      }
    }
  }
  else {
    if(http_server_swich_get_req(req, http_login_page_urls, sizeof(http_login_page_urls) / sizeof(t_http_page_url)) != ESP_OK){
        if (strstr(req->uri, ".html") != NULL) {
          httpd_resp_send_redirect(req, http_redirect_url);
        }
        else{
          httpd_resp_send_404(req);
        }
    }
  }

  /* memory clean up */
  if (host != NULL) {
    free(host);
  }

  return ret;
}

/* URI wild card for any GET request */
static const httpd_uri_t http_server_get_request = {
    .uri       = "*",
    .method    = HTTP_GET,
    .handler   = http_server_get_handler
};

static const httpd_uri_t http_server_post_request = {
    .uri    = "*",
    .method = HTTP_POST,
    .handler = http_server_post_handler
};

static const httpd_uri_t http_server_delete_request = {
    .uri    = "*",
    .method = HTTP_DELETE,
    .handler = http_server_delete_handler
};

#define check_and_free_memory(_mem_) do{ \
if (_mem_) { \
  free(_mem_); \
  _mem_ = NULL; \
} \
} while(0)

static void http_app_stop_task()
{
  if (httpd_handle != NULL) {
    /* stop server */
    httpd_stop(httpd_handle);
//    /* dealloc URLs */
    check_and_free_memory(http_redirect_url);
    httpd_handle = NULL;
  }
  login_ip_u32 = 0;
  
  vTaskDelete(NULL);
}

void http_app_stop() {

  if (httpd_handle != NULL) {
    xTaskCreate(http_app_stop_task, "http_app_stop_task", 1024, NULL, CONFIG_WIFI_MANAGER_TASK_PRIORITY + 1, NULL);
//     /* stop server */
//     httpd_stop(httpd_handle);
// //    /* dealloc URLs */
//     check_and_free_memory(http_redirect_url);
//     httpd_handle = NULL;
  }
  // // login_flg = false;
  // login_ip_u32 = 0;
}

// /**
//  * @brief helper to generate URLs of the wifi manager
//  */
// static char* http_app_generate_url(const char* page){

//     char* ret;

//     int root_len = strlen(CONFIG_WEBAPP_LOCATION);
//     const size_t url_sz = sizeof(char) * ( (root_len+1) + ( strlen(page) + 1) );

//     ret = malloc(url_sz);
//     memset(ret, 0x00, url_sz);
//     strcpy(ret, CONFIG_WEBAPP_LOCATION);
//     ret = strcat(ret, page);

//     return ret;
// }


void http_app_start(bool lru_purge_enable, char* root_ip)
{

  esp_err_t err;

  // login_flg = false;
  login_ip_u32 = 0;

  if(httpd_handle == NULL){

      httpd_config_t config = HTTPD_DEFAULT_CONFIG();

      // Start the httpd server
      ESP_LOGI(TAG, "Starting server on ip: %s", root_ip);
      ESP_LOGI(TAG, "Starting server on port: '%d'", config.server_port);

      /* this is an important option that isn't set up by default.
       * We could register all URLs one by one, but this would not work while the fake DNS is active */
      config.uri_match_fn = httpd_uri_match_wildcard;
      config.lru_purge_enable = lru_purge_enable;

      /* generate the URLs */
      if(http_redirect_url == NULL){
          int root_len = strlen(CONFIG_WEBAPP_LOCATION);

          /* redirect url */
          size_t redirect_sz = 22 + root_len + 1; /* strlen(http://255.255.255.255) + strlen("/") + 1 for \0 */
          http_redirect_url = malloc(sizeof(char) * redirect_sz);
          *http_redirect_url = '\0';

          if(root_len == 1){
              // snprintf(http_redirect_url, redirect_sz, "http://%s", CONFIG_DEFAULT_AP_IP);
              snprintf(http_redirect_url, redirect_sz, "http://%s", root_ip);
          }
          else{
              // snprintf(http_redirect_url, redirect_sz, "http://%s%s", CONFIG_DEFAULT_AP_IP, CONFIG_WEBAPP_LOCATION);
              snprintf(http_redirect_url, redirect_sz, "http://%s%s", root_ip, CONFIG_WEBAPP_LOCATION);
          }

      }

       //   create timer for unused logout 
      http_server_logout_timer = xTimerCreate(NULL, pdMS_TO_TICKS(5*60*1000), pdFALSE, (void *)0, logout_timer_ap_cb);

      err = httpd_start(&httpd_handle, &config);

      if (err == ESP_OK) {
          ESP_LOGI(TAG, "Registering URI handlers");
          httpd_register_uri_handler(httpd_handle, &http_server_get_request);
          httpd_register_uri_handler(httpd_handle, &http_server_post_request);
          httpd_register_uri_handler(httpd_handle, &http_server_delete_request);
      }
  }
}


