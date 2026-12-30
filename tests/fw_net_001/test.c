/* Real lifecycle code, deterministic scheduler and resource failures. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int esp_err_t, wifi_mode_t, wm_service_t, EventBits_t;
typedef uint32_t TickType_t;
typedef void *httpd_handle_t;
enum {ESP_OK,ESP_ERR_INVALID_ARG,ESP_ERR_HTTPD_ALLOC_MEM,ESP_FAIL,ESP_ERR_HTTPD_TASK,
 ESP_ERR_TIMEOUT,ESP_ERR_INVALID_STATE,PF_INET,SOCK_STREAM,AF_INET,INADDR_ANY,
 IPPROTO_UDP,SOCK_DGRAM,HTTPD_CTRL_SHUTDOWN,THREAD_RUNNING,THREAD_STOPPING,THREAD_STOPPED};
struct in_addr { unsigned s_addr; };
struct sockaddr_in {int sin_family; struct in_addr sin_addr; int sin_port;};
typedef struct {
 int server_port,ctrl_port,backlog_conn,stack_size,task_priority,max_uri_handlers;
 int max_open_sockets,max_resp_headers,lru_purge_enable;
 void *global_user_ctx,*global_transport_ctx;
 void (*global_user_ctx_free_fn)(void *),(*global_transport_ctx_free_fn)(void *);
} httpd_config_t;
typedef int httpd_uri_t;
struct sock_db {int fd;};
struct resp_hdr {int x;};
struct httpd_req_aux {void *resp_hdrs;};
struct httpd_data {
 httpd_config_t config;
 int listen_fd,ctrl_fd,msg_fd;
 struct httpd_req_aux hd_req_aux;
 void *hd_sd,*hd_calls;
 struct {int handle,status;} hd_td;
};
enum {HTTPD_CTRL_WORK=42};
struct httpd_ctrl_data {int hc_msg; void (*hc_work)(void *); void *hc_work_arg;};
static int live, allocated, fail_at, stage, starts, sends, waits, route_error;
static bool used[4], send_error, drop, complete;
static struct httpd_data *worker;
static httpd_handle_t httpd_handle;
static bool fault(void) {return ++stage == fail_at;}
static void *allocate(size_t n,size_t size) {
 if (fault()) return NULL;
 void *p=calloc(n,size);
 assert(p); ++allocated; return p;
}
static void release(void *p) {assert(p && allocated>0); --allocated; free(p);}
static int acquire(void) {
 if (fault()) return -1;
 for(int i=1;i<=3;i++) if(!used[i]) {used[i]=true; ++live; return i;}
 abort();
}
static void close_fd(int fd) {
 assert(fd>=1 && fd<=3 && used[fd]); used[fd]=false; --live;
}
static int launch(struct httpd_data *hd) {
 if(fault()) return ESP_FAIL;
 assert(!worker && live==3);
 worker=hd; ++starts; hd->hd_td.status=THREAD_RUNNING; return ESP_OK;
}
static void finish_worker(void);
static void httpd_process_ctrl_msg(struct httpd_data *hd);
static struct httpd_ctrl_data message;
static int recv(int fd, void *out, int size, int flags) {
 assert(fd==worker->ctrl_fd && used[fd] && size==sizeof(message));
 memcpy(out,&message,sizeof(message));
 return size;
}
static int send_control(int fd, const struct httpd_ctrl_data *msg, int size) {
 assert(used[fd] && worker);
 ++sends;
 if(send_error) return -1;
 if(!drop) {
  message=*msg;
  httpd_process_ctrl_msg(worker);
 }
 return size;
}
static void sleep_ms(int ms) {
 assert(ms==20 && ++waits<10000);
 if(complete && worker->hd_td.status==THREAD_STOPPING) finish_worker();
}
#define calloc allocate
#define free release
#define socket(...) acquire()
#define bind(fd,addr,size) ((void)(addr),fault()?-1:0)
#define close close_fd
#define listen(...) (fault()?-1:0)
#define htonl(x) (x)
#define htons(x) (x)
#define inet_aton(...) ((void)0)
#define inet_pton(a,b,c) ((void)(c),1)
#define ESP_LOGE(...)
#define ESP_LOGW(...)
#define ESP_LOGI(...)
#define ESP_LOGD(...)
#define httpd_unregister_all_uri_handlers(...)
#define httpd_sess_init(...)
#define httpd_os_thread_create(a,b,c,d,e,hd) launch(hd)
#define cs_send_to_ctrl_sock(fd,p,msg,n) send_control(fd,msg,n)
#define httpd_os_thread_sleep sleep_ms
#define httpd_os_thread_delete()
#define httpd_close_all_sessions(...)
#define httpd_server(hd) ESP_FAIL
#define HTTPD_DEFAULT_CONFIG() { .max_open_sockets=7,.max_resp_headers=8 }
#define CONFIG_WEBAPP_LOCATION "/"
#define ARRAY_SIZE(x) 1
#define HTTP_LED_MAP_ROUTE_COUNT 1
#define http_app_register_uri_routes() route_error
#define http_session_clear()
#define http_udp_start() true
#define http_udp_stop()
#define xTimerCreate(...) ((void*)1)
static void *http_server_logout_timer;
static char redirect_buffer[64], *http_redirect_url;

enum { WIFI_MODE_AP=1,WIFI_MODE_STA,WIFI_MODE_APSTA,CONNECTION_REQUEST_AUTO_RECONNECT,
 CONNECTION_REQUEST_USER,CONNECTION_REQUEST_RESTORE_CONNECTION,WM_SERVICE_NONE,WM_SERVICE_AP,
 WM_SERVICE_STA,WIFI_AUTH_OPEN,WIFI_AUTH_WPA2_PSK,WM_LINK_UP,WM_LINK_DOWN };
typedef struct {uint32_t addr;} ip4_addr_t;
typedef struct {struct {ip4_addr_t ip;} ip_info;} system_event_sta_got_ip_t;
typedef struct {int reason;} system_event_sta_disconnected_t;
typedef struct {
 bool ap_changed,ap_started,scan_done,ip_lost;
 int link;
 system_event_sta_disconnected_t disconnected;
 system_event_sta_got_ip_t got_ip;
} wm_pending_t;
typedef struct {struct {uint8_t ssid[32],password[64];struct {int authmode;} threshold;} sta;} wifi_config_t;
typedef struct {bool nw_enable;struct {char ssid[33],pswd[65];} nw;} t_settings;
static t_settings saved={true,{"home","password"}};
static wifi_config_t sta_config;
static wm_pending_t pending;
static bool connecting,sta_allowed,retry_pending,shutdown_pending,scan_pending,scan_cancel_pending,
 sta_ip_dirty,ap_fallback_pending,ap_started,service_dirty,recovering_sta,http_running,
 http_stop_pending,dns_running;
static unsigned now,connect_started,retry_started,scan_started,shutdown_started,service_attempt,
 background_started,sta_ip,service_ip;
static int retries,retry_reason,current_mode,calls,service_mode;
static int connect_sta(void) { assert(!connecting && sta_ip==0); ++calls; return ESP_OK; }
#define settings_snapshot(p) (*(p)=saved,true)
#define CONFIG_DEFAULT_AP_IP "10.10.0.1"
#define IP4ADDR_STRLEN_MAX 16
#define ip4addr_ntoa_r(ip,buf,n) (snprintf(buf,n,"%u",(ip)->addr),buf)
#define WPA2_MINIMUM_PASSWORD_LENGTH 8
#define WIFI_MANAGER_REQUEST_STA_CONNECT_BIT 1
#define xEventGroupGetBits(...) 0
#define xEventGroupClearBits(...)
#define xEventGroupSetBits(...)
#define taskENTER_CRITICAL()
#define taskEXIT_CRITICAL()
#define xTaskGetTickCount() now
#define pdMS_TO_TICKS(t) ((t)/10)
#define wm_try_update_sta_ip_string(x) true
#define wm_cancel_timer(...)
#define wm_arm_timer(...)
#define wm_callback(...)
#define wm_scan_done()
static bool mode_error;
#define esp_wifi_set_mode(m) (mode_error ? ESP_FAIL : ESP_OK)
#define esp_wifi_set_config(...) ESP_OK
#define esp_wifi_scan_stop() ESP_OK
#define esp_wifi_connect() connect_sta()
#define mqtt_service_sta_ready()
#define dns_server_start()
#define dns_server_stop()
#include "production.inc"

static void finish_worker(void) {
 assert(worker && worker->hd_td.status==THREAD_STOPPING);
 httpd_thread(worker); /* run actual worker epilogue with server loop terminating */
 worker=NULL;
}
static void tick(unsigned ms) {
 now+=ms/10;
 wm_check_sta_settings();
 wm_process_pending();
 wm_process_deadlines();
}
static void up(unsigned addr) {
 pending.link=WM_LINK_UP; pending.got_ip.ip_info.ip.addr=addr; tick(0);
}
static void down(void) {pending.link=WM_LINK_DOWN;tick(0);}
static void ap(bool active) {pending.ap_changed=true;pending.ap_started=active;tick(0);}
static void clean(void) {
 assert(!allocated && !live && !worker && !httpd_handle && !http_redirect_url);
 assert(server_state==HTTP_STOPPED);
}

int main(void) {
 complete=true;
 for(int cycle=0;cycle<100;cycle++) {
  for(int fail=1;fail<=11;fail++) {
   stage=0;fail_at=fail;
   assert(http_app_start_checked(true,"1")!=ESP_OK);
   clean();
   fail_at=stage=0;
   assert(http_app_start_checked(true,"1")==ESP_OK && stage==11);
   assert(http_app_stop_sync()==ESP_OK);
   clean();
  }
 }
 puts("NET-02 PASS: 1100 partial starts and successful retries, zero retained allocations/fds");
 waits=sends=0;
 route_error=ESP_FAIL;send_error=true;
 assert(http_app_start_checked(true,"1")==ESP_FAIL);
 assert(server_state==HTTP_STOP_PENDING && live==3 && allocated==4);
 assert(http_app_start_checked(true,"1")==ESP_ERR_INVALID_STATE);
 route_error=0; send_error=false;drop=true;
 assert(http_app_stop_sync()==ESP_ERR_TIMEOUT && waits==5);
 drop=false;complete=false;
 assert(http_app_stop_sync()==ESP_ERR_TIMEOUT && waits==10);
 assert(http_app_stop_sync()==ESP_ERR_TIMEOUT && sends==3);
 finish_worker();
 assert(live==1 && allocated==4);
 assert(http_app_stop_sync()==ESP_OK && sends==3);
 clean();
 assert(http_app_stop_sync()==ESP_OK);
 complete=true;
 assert(wifi_manager_fetch_wifi_sta_config());
 wm_connect(CONNECTION_REQUEST_RESTORE_CONNECTION);
 up(1);
 assert(service_ip==1 && http_running);
 int old=starts;
 drop=true;
 down();
 assert(http_stop_pending && starts==old);
 tick(5000);up(1);
 assert(http_stop_pending && starts==old && sta_ip==1);
 drop=false;
 tick(1000);
 assert(starts==old+1 && service_ip==1 && !http_stop_pending);
 complete=false;
 down();tick(5000);up(2);
 assert(service_dirty && http_stop_pending && starts==old+1);
 finish_worker();complete=true;tick(1000);
 assert(starts==old+2 && service_ip==2 && !service_dirty);
 assert(!strcmp(http_redirect_url,"http://2"));
 puts("NET-03 PASS: failed send, loss, resend, late stop, rollback, same/new IP during STOPPING");
 down();
 int before=calls;
 for(int i=0;i<3;i++) {
  tick(4990);assert(calls==before+i);
  tick(10);assert(connecting && calls==before+i+1);down();
 }
 assert(recovering_sta && current_mode==WIFI_MODE_AP && !retry_pending);
 ap(true);
 old=starts;
 for(int i=0;i<2880;i++) {
  tick(29990);assert(!connecting);
  tick(10);assert(connecting && current_mode==WIFI_MODE_APSTA);
  tick(0);assert(calls==before+4+i);
  down();assert(recovering_sta && starts==old && service_mode==WM_SERVICE_AP);
 }
 tick(30000);up(2);assert(service_ip==2 && shutdown_pending && !recovering_sta);
 down();assert(recovering_sta && !shutdown_pending);
 tick(30000);up(3);assert(service_ip==3);
 tick(59990);assert(current_mode==WIFI_MODE_APSTA);
 tick(10);assert(current_mode==WIFI_MODE_STA);ap(false);
 pending.ip_lost=true;tick(0);mode_error=true;tick(30000);
 assert(ap_fallback_pending && recovering_sta);
 down();mode_error=false;tick(1000);
 assert(!ap_fallback_pending && current_mode==WIFI_MODE_AP);
 assert(recovering_sta && !sta_allowed);ap(true);
 tick(30000);up(4);assert(service_ip==4);
 down();tick(30000);assert(connecting);
 strcpy(saved.nw.ssid,"other");
 up(5);assert(!sta_ip && !connecting && recovering_sta);
 tick(30000);assert(connecting && !strcmp((char*)sta_config.sta.ssid,"other"));
 wm_disconnect();before=calls;tick(60000);assert(!recovering_sta && calls==before);
 assert(wifi_manager_fetch_wifi_sta_config());
 wm_auto_ap("test");wm_start_ap();tick(60000);assert(calls==before);
 wm_auto_ap("test");saved.nw.ssid[0]=0;tick(30000);tick(60000);
 assert(!wifi_manager_fetch_wifi_sta_config() && !recovering_sta && calls==before);
 assert(http_app_stop_sync()==ESP_OK);clean();
 puts("NET-01 PASS: 24h retries, preserved AP, DHCP, reconnect, configuration and manual cancellation");
}
