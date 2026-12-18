/*
 * @FilePath: http_led_map.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef HTTP_LED_MAP_H
#define HTTP_LED_MAP_H

#include "esp_http_server.h"

#define HTTP_LED_MAP_ROUTE_COUNT 9U
extern const httpd_uri_t http_led_map_routes[HTTP_LED_MAP_ROUTE_COUNT];
bool http_led_map_authorized(httpd_req_t *req);

#endif
