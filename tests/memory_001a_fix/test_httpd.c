#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *httpd_handle_t;
typedef int httpd_method_t;
typedef int esp_err_t;
typedef int httpd_err_resp_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_ARG, ESP_ERR_HTTPD_ALLOC_MEM,
       ESP_ERR_HTTPD_HANDLER_EXISTS, ESP_ERR_HTTPD_HANDLERS_FULL,
       ESP_ERR_HTTPD_HANDLER_NOT_FOUND, ESP_ERR_NOT_FOUND, ESP_ERR_HTTPD_TASK,
       HTTPD_404_NOT_FOUND, HTTPD_405_METHOD_NOT_ALLOWED, UF_PATH,
       HTTPD_CTRL_SHUTDOWN, THREAD_STOPPING, THREAD_STOPPED, ESP_ERR_TIMEOUT };

typedef struct { const char *uri; httpd_method_t method; void *user_ctx; } httpd_req_t;
typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *);
    void *user_ctx;
} httpd_uri_t;
struct http_parser_url { unsigned field_set; struct { size_t off, len; } field_data[16]; };
typedef struct {
    uint16_t max_uri_handlers, max_open_sockets, max_resp_headers, ctrl_port;
    size_t stack_size;
    unsigned task_priority;
    void *global_user_ctx, *global_transport_ctx;
    void (*global_user_ctx_free_fn)(void *), (*global_transport_ctx_free_fn)(void *);
} httpd_config_t;
struct sock_db { int unused; };
struct resp_hdr { int unused; };
struct httpd_req_aux { struct resp_hdr *resp_hdrs; struct http_parser_url url_parse_res; };
struct httpd_ctrl_data { int hc_msg; };
struct httpd_data {
    httpd_config_t config;
    httpd_uri_t **hd_calls;
    struct sock_db *hd_sd;
    struct httpd_req_aux hd_req_aux;
    httpd_req_t hd_req;
    struct { int handle, status; } hd_td;
    int msg_fd, ctrl_fd, listen_fd;
};

#define ESP_LOGD(tag, ...) ((void)(tag))
#define ESP_LOGW ESP_LOGD
#define ESP_LOGE ESP_LOGD
#define LOG_FMT(x) (x)

static size_t live;
static bool fail_object, fail_uri;

static void *tracked_malloc(size_t size)
{
    void *ptr = malloc(size);
    assert(ptr);
    ++live;
    return ptr;
}

static void *route_malloc(size_t size)
{
    return fail_object ? NULL : tracked_malloc(size);
}

static void *tracked_calloc(size_t count, size_t size)
{
    void *ptr = tracked_malloc(count * size);
    memset(ptr, 0, count * size);
    return ptr;
}

static char *tracked_strdup(const char *text)
{
    if (fail_uri) return NULL;
    size_t len = strlen(text) + 1;
    return memcpy(tracked_malloc(len), text, len);
}

static void tracked_free(void *ptr)
{
    if (ptr) {
        assert(live != 0);
        --live;
        free(ptr);
    }
}

static esp_err_t httpd_server_init(struct httpd_data *hd) { (void)hd; return ESP_OK; }
static void httpd_sess_init(struct httpd_data *hd) { (void)hd; }
static void httpd_thread(void *arg) { (void)arg; }

static esp_err_t httpd_os_thread_create(int *handle, const char *name, size_t size, unsigned prio,
                                       void (*thread)(void *), struct httpd_data *hd)
{
    (void)handle; (void)name; (void)size; (void)prio; (void)thread;
    hd->hd_td.status = THREAD_STOPPED; /* The host fixture has no server thread. */
    return ESP_OK;
}

static int close(int fd) { (void)fd; return 0; }
static void cs_free_ctrl_sock(int fd) { (void)fd; }
static int cs_send_to_ctrl_sock(int fd, int port, void *msg, size_t size)
{
    (void)fd; (void)port; (void)size;
    assert(((struct httpd_ctrl_data *)msg)->hc_msg == HTTPD_CTRL_SHUTDOWN);
    return (int)size;
}

static void httpd_os_thread_sleep(int ms) { (void)ms; abort(); }
static esp_err_t httpd_resp_send_err(httpd_req_t *req, httpd_err_resp_t err)
{
    (void)req;
    return err;
}

#define malloc route_malloc
#define calloc tracked_calloc
#define strdup tracked_strdup
#define free tracked_free
#include "sdk_httpd.inc"
#undef malloc
#undef calloc
#undef strdup
#undef free

static esp_err_t handler(httpd_req_t *req) { (void)req; return ESP_OK; }

static httpd_handle_t start(void)
{
    const httpd_config_t config = {.max_uri_handlers = 4, .max_open_sockets = 1,
                                  .max_resp_headers = 1};
    httpd_handle_t handle = NULL;
    assert(httpd_start(&handle, &config) == ESP_OK && handle);
    assert(live == 4);
    return handle;
}

static void stop(httpd_handle_t handle)
{
    assert(httpd_stop(handle) == ESP_OK);
    assert(live == 0);
}

int main(void)
{
    const httpd_uri_t first = {.uri = "/first", .method = 1, .handler = handler};
    const httpd_uri_t second = {.uri = "/second", .method = 1, .handler = handler};
    const httpd_uri_t third = {.uri = "/third", .method = 1, .handler = handler};
    for (int cycle = 0; cycle < 100; ++cycle) {
        for (int previous = 0; previous <= 2; previous += 2) {
            for (int failure = 0; failure < 2; ++failure) {
                struct httpd_data *hd = start();
                if (previous) {
                    assert(httpd_register_uri_handler(hd, &first) == ESP_OK);
                    assert(httpd_register_uri_handler(hd, &second) == ESP_OK);
                }
                httpd_uri_t *saved[2] = {hd->hd_calls[0], hd->hd_calls[1]};
                fail_object = failure == 0;
                fail_uri = failure == 1;
                assert(httpd_register_uri_handler(hd, &third) == ESP_ERR_HTTPD_ALLOC_MEM);
                fail_object = fail_uri = false;
                assert(hd->hd_calls[previous] == NULL && hd->hd_calls[3] == NULL);
                assert(hd->hd_calls[0] == saved[0] && hd->hd_calls[1] == saved[1]);
                if (previous) {
                    assert(strcmp(saved[0]->uri, first.uri) == 0);
                    assert(strcmp(saved[1]->uri, second.uri) == 0);
                }
                assert(live == 4u + (size_t)previous * 2);
                stop(hd);

                hd = start();
                assert(httpd_register_uri_handler(hd, &first) == ESP_OK);
                assert(httpd_register_uri_handler(hd, &first) == ESP_ERR_HTTPD_HANDLER_EXISTS);
                assert(httpd_unregister_uri_handler(hd, first.uri, first.method) == ESP_OK);
                assert(hd->hd_calls[0] == NULL && live == 4);
                assert(httpd_register_uri_handler(hd, &third) == ESP_OK);
                assert(strcmp(hd->hd_calls[0]->uri, third.uri) == 0);
                assert(hd->hd_calls[0]->handler == handler);
                stop(hd);
            }
        }
    }
    puts("MEM-02: HTTPD allocation failures, stop, restart and reuse PASS");
}
