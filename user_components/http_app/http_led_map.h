#ifndef HTTP_LED_MAP_H
#define HTTP_LED_MAP_H

#include "esp_http_server.h"

#define HTTP_LED_MAP_ROUTE_COUNT 9U
extern const httpd_uri_t http_led_map_routes[HTTP_LED_MAP_ROUTE_COUNT];
bool http_led_map_authorized(httpd_req_t *req);

#endif
