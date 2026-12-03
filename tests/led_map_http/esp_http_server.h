#ifndef LED_MAP_HTTP_SERVER_H
#define LED_MAP_HTTP_SERVER_H
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
enum {HTTP_GET, HTTP_POST, HTTP_DELETE};
#define HTTPD_SOCK_ERR_TIMEOUT (-3)
typedef struct {
    int method;
    const char *uri;
    size_t content_len;
    void *user_ctx;
} httpd_req_t;
typedef struct {
    const char *uri;
    int method;
    esp_err_t (*handler)(httpd_req_t *);
    void *user_ctx;
} httpd_uri_t;
esp_err_t httpd_resp_set_status(httpd_req_t *, const char *);
esp_err_t httpd_resp_set_type(httpd_req_t *, const char *);
esp_err_t httpd_resp_set_hdr(httpd_req_t *, const char *, const char *);
esp_err_t httpd_resp_send(httpd_req_t *, const char *, size_t);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *, const char *, char *, size_t);
size_t httpd_req_get_hdr_value_len(httpd_req_t *, const char *);
esp_err_t httpd_req_get_url_query_str(httpd_req_t *, char *, size_t);
int httpd_req_to_sockfd(httpd_req_t *);
int httpd_req_recv(httpd_req_t *, char *, size_t);
#endif
