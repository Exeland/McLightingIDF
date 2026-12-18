/*
 * @FilePath: webfiles.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-07
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef _WEBFILES_H_
#define _WEBFILES_H_

#include "web_assets.h"

#ifndef ICACHE_RODATA_ATTR
#define ICACHE_RODATA_ATTR
#endif

typedef struct
{
  const char *page;
  int size;
} t_page_data;

typedef struct
{
  const char *url;
  int type;
  void *data;
} t_http_page_url;

const char http_abouthtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "about.html";
const t_page_data page_data_abouthtml = {.page = WEB_DATA(abouthtml), .size = WEB_SIZE(abouthtml)};
#define DEFF_PAGE_URL_ABOUTHTML {.url = http_abouthtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_abouthtml}

const char http_indexhtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "index.html";
const t_page_data page_data_indexhtml = {.page = WEB_DATA(indexhtml), .size = WEB_SIZE(indexhtml)};
#define DEFF_PAGE_URL_INDEXHTML {.url = http_indexhtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_indexhtml}

const char http_loginhtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "login.html";
const t_page_data page_data_loginhtml = {.page = WEB_DATA(loginhtml), .size = WEB_SIZE(loginhtml)};
#define DEFF_PAGE_URL_LOGINHTML {.url = http_loginhtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_loginhtml}

const char http_modeshtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "modes.html";
const t_page_data page_data_modeshtml = {.page = WEB_DATA(modeshtml), .size = WEB_SIZE(modeshtml)};
#define DEFF_PAGE_URL_MODESHTML {.url = http_modeshtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_modeshtml}

const char http_ledmaphtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "ledmap.html";
const t_page_data page_data_ledmaphtml = {.page = WEB_DATA(ledmaphtml), .size = WEB_SIZE(ledmaphtml)};
#define DEFF_PAGE_URL_LEDMAPHTML {.url = http_ledmaphtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_ledmaphtml}

const char http_settingshtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "settings.html";
const t_page_data page_data_settingshtml = {.page = WEB_DATA(settingshtml), .size = WEB_SIZE(settingshtml)};
#define DEFF_PAGE_URL_SETTINGSHTML {.url = http_settingshtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_settingshtml}

const char http_upgradehtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "upgrade.html";
const t_page_data page_data_upgradehtml = {.page = WEB_DATA(upgradehtml), .size = WEB_SIZE(upgradehtml)};
#define DEFF_PAGE_URL_UPGRADEHTML {.url = http_upgradehtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_upgradehtml}

const char http_wheelhtml_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "wheel.html";
const t_page_data page_data_wheelhtml = {.page = WEB_DATA(wheelhtml), .size = WEB_SIZE(wheelhtml)};
#define DEFF_PAGE_URL_WHEELHTML {.url = http_wheelhtml_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_HTML, .data = (void *)&page_data_wheelhtml}

const char http_controljs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/control.js";
const t_page_data page_data_controljs = {.page = WEB_DATA(controljs), .size = WEB_SIZE(controljs)};
#define DEFF_PAGE_URL_CONTROLJS {.url = http_controljs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_controljs}

const char http_modesjs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/modes.js";
const t_page_data page_data_modesjs = {.page = WEB_DATA(modesjs), .size = WEB_SIZE(modesjs)};
#define DEFF_PAGE_URL_MODESJS {.url = http_modesjs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_modesjs}

const char http_settingsjs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/settings.js";
const t_page_data page_data_settingsjs = {.page = WEB_DATA(settingsjs), .size = WEB_SIZE(settingsjs)};
#define DEFF_PAGE_URL_SETTINGSJS {.url = http_settingsjs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_settingsjs}

const char http_ledmapjs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/ledmap.js";
const t_page_data page_data_ledmapjs = {.page = WEB_DATA(ledmapjs), .size = WEB_SIZE(ledmapjs)};
#define DEFF_PAGE_URL_LEDMAPJS {.url = http_ledmapjs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_ledmapjs}

const char http_sitejs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/site.js";
const t_page_data page_data_sitejs = {.page = WEB_DATA(sitejs), .size = WEB_SIZE(sitejs)};
#define DEFF_PAGE_URL_SITEJS {.url = http_sitejs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_sitejs}

const char http_upgradejs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/upgrade.js";
const t_page_data page_data_upgradejs = {.page = WEB_DATA(upgradejs), .size = WEB_SIZE(upgradejs)};
#define DEFF_PAGE_URL_UPGRADEJS {.url = http_upgradejs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_upgradejs}

const char http_wheeljs_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "js/wheel.js";
const t_page_data page_data_wheeljs = {.page = WEB_DATA(wheeljs), .size = WEB_SIZE(wheeljs)};
#define DEFF_PAGE_URL_WHEELJS {.url = http_wheeljs_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JS, .data = (void *)&page_data_wheeljs}

const char http_stylecss_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "style.css";
const t_page_data page_data_stylecss = {.page = WEB_DATA(stylecss), .size = WEB_SIZE(stylecss)};
#define DEFF_PAGE_URL_STYLECSS {.url = http_stylecss_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_CSS, .data = (void *)&page_data_stylecss}

const char http_modesjson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "modes.json";

const char http_sett_apjson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "sett_ap.json";

const char http_sett_authjson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "sett_auth.json";

const char http_sett_menujson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "sett_menu.json";
const t_page_data page_data_sett_menujson = {.page = WEB_DATA(sett_menujson), .size = WEB_SIZE(sett_menujson)};
#define DEFF_PAGE_URL_SETT_MENUJSON {.url = http_sett_menujson_url, .type = DEFF_HTTP_PAGE_TYPE_GZIP_JSON, .data = (void *)&page_data_sett_menujson}

const char http_sett_nwjson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "sett_nw.json";

const char http_sett_sysjson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "sett_sys.json";

const char http_statejson_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "state.json";

const char http_defaultlang_url[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION "lang/default.lang";

#endif //_WEBFILES_H_
