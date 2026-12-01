/*
 * json_maker.c
 *
 *  Created on: Dec 22, 2021
 *      Author: exeland
 */

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_log.h"

#include "../cJSON/cJSON.h"
#include "../../main/led_animator.h"
#include "../settings/settings.h"
#include "json_maker.h"

#define JSON_MAKER_BUFF_LEN   512

static const char *TAG = "JSONMAKER";

static const char *json_tag_dev_type     = "dev_type";
static const char *json_tag_Rp           = "Rp";
static const char *json_tag_Rn           = "Rn";
static const char *json_tag_V            = "V";
static const char *json_tag_events       = "evnts";

static const char *json_tag_t_on          = "t_on";
static const char *json_tag_t             = "t";
static const char *json_tag_trig          = "trigger";
static const char *json_tag_Rtrig         = "Rtrig";
static const char *json_tag_relay         = "relay";
static const char *json_tag_parity        = "parity";
static const char *json_tag_speed         = "speed";

static const char *json_tag_id            = "id";
static const char *json_tag_id_pswd       = "pswd";
static const char *json_tag_id_ssid       = "ssid";
static const char *json_tag_id_enbl       = "enbl";
static const char *json_tag_id_hst        = "hst";
static const char *json_tag_id_prt        = "prt";
static const char *json_tag_id_usr        = "usr";
static const char *json_tag_id_clnt       = "clnt";
static const char *json_tag_id_tpc        = "tpc";
static const char *json_tag_id_lang       = "lang";
static const char *json_tag_id_Tdspl      = "Tdspl";
static const char *json_tag_id_proto      = "proto";
static const char *json_tag_id_id         = "id";
// static const char *json_tag_id_time       = "time";
// static const char *json_tag_id_t          = "t";
// static const char *json_tag_id_tz         = "tz";
// static const char *json_tag_id_btn_sync_t = "btn_sync_t";
// static const char *json_tag_id_srv        = "srv";
// static const char *json_tag_id_type       = "type";
// static const char *json_tag_value   = "val";

SemaphoreHandle_t json_mutex = NULL;

typedef struct s_measure_jsons{
  cJSON *root;
  cJSON *dev_type;
  cJSON *Rp;
  cJSON *Rn;
  cJSON *V;
  cJSON *events;
}t_measure_jsons;

typedef struct s_sett_logic_alrm_jsons{
  cJSON *root;
  cJSON *R;
  cJSON *relay;
}t_sett_logic_alrm_jsons;

#define LOGIC_ALRM_CNT    (2)
typedef struct s_sett_logic_jsons{
  cJSON *root;
  t_sett_logic_alrm_jsons alrm[LOGIC_ALRM_CNT];
  cJSON *trig;
  cJSON *t_on;
  cJSON *t;
}t_sett_logic_jsons;

typedef struct s_sett_wnw_jsons{
  cJSON *root;
  cJSON *id;
  cJSON *speed;
  cJSON *parity;
}t_sett_wnw_jsons;

typedef struct s_sett_auth_jsons{
  cJSON *root;
  cJSON *pw;
}t_sett_auth_jsons;

typedef struct s_sett_ap_jsons{
  cJSON *root;
  cJSON *ssid;
  cJSON *pw;
}t_sett_ap_jsons;

typedef struct s_sett_nw_jsons{
  cJSON *root;
  cJSON *enable;
  cJSON *ssid;
  cJSON *pw;
  cJSON *proto;
}t_sett_nw_jsons;

typedef struct s_sett_mqtt_jsons{
  cJSON *root;
  cJSON  *host;
  cJSON  *port;
  cJSON  *client;
  cJSON  *user;
  cJSON  *pswd;
  cJSON  *topic;
  cJSON  *full_topic;
}t_sett_mqtt_jsons;

typedef struct s_sett_mdb_jsons{
  cJSON  *root;
  cJSON  *port;
  cJSON  *dev_id;
}t_sett_mdb_jsons;

typedef struct s_sett_system_jsons{
  cJSON *root;
  cJSON *lang;
  cJSON *Tdisp;
}t_sett_system_jsons;

typedef struct s_sett_jsons{
  t_sett_auth_jsons         auth;
  t_sett_ap_jsons           ap;
  t_sett_nw_jsons           nw;
  t_sett_mqtt_jsons         mqtt;
  t_sett_mdb_jsons          mdb;
  t_sett_system_jsons       sys;
  char*                     json_print_buff;
}t_sett_jsons;

// static char *json_print_buff = NULL;

static t_measure_jsons *measure_jsons = NULL;
static t_sett_logic_jsons *sett_logic_jsons = NULL;
static t_sett_jsons *sett_jsons = NULL;
static t_sett_wnw_jsons *sett_wnw = NULL;

bool lock_json_buffer(TickType_t xTicksToWait){
  if(json_mutex){
    if( xSemaphoreTake(json_mutex, xTicksToWait ) == pdTRUE ) {
      return true;
    }
    else{
      return false;
    }
  }
  else{
    return false;
  }

}

void unlock_json_buffer(void){
  xSemaphoreGive(json_mutex );
}

char *get_meas_json_data(void){
  t_controller_icr425_data* meas = controller_icr425_meas_data();
  cJSON_SetIntValue(measure_jsons->dev_type, controller_icr425_get_type());
  if (controller_icr425_update_meas_data_hw(1000)&&
      (meas != NULL))
  {
    cJSON_SetIntValue(measure_jsons->Rp, meas->Rp);
    cJSON_SetIntValue(measure_jsons->Rn, meas->Rn);
    cJSON_SetIntValue(measure_jsons->V, meas->V);
    cJSON_SetIntValue(measure_jsons->events, meas->event);
  }

  cJSON_PrintPreallocated(measure_jsons->root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);
  return sett_jsons->json_print_buff;
}

char *get_sett_auth_json_data(void){
  t_settings* sett = settings_get();

  cJSON_SetValuestring(sett_jsons->auth.pw, sett->auth.pswd);
  cJSON_PrintPreallocated(sett_jsons->auth.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_ap_json_data(void){
  t_settings* sett = settings_get();

  cJSON_SetValuestring(sett_jsons->ap.ssid, sett->ap.ssid);
  cJSON_SetValuestring(sett_jsons->ap.pw, sett->ap.pswd);

  cJSON_PrintPreallocated(sett_jsons->ap.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_nw_json_data(void){
  t_settings* sett = settings_get();

  cJSON_SetBoolValue(sett_jsons->nw.enable, sett->nw_enable);
  cJSON_SetValuestring(sett_jsons->nw.ssid, sett->nw.ssid);
  cJSON_SetValuestring(sett_jsons->nw.pw, sett->nw.pswd);
  cJSON_SetValuestring(sett_jsons->nw.proto, settings_protocol_val_get(sett->protocol));

  cJSON_PrintPreallocated(sett_jsons->nw.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_mqtt_json_data(void){
  t_settings* sett = settings_get();

  cJSON_SetValuestring(sett_jsons->mqtt.host, sett->mqtt.host);
  cJSON_SetIntValue(sett_jsons->mqtt.port, sett->mqtt.port);
  cJSON_SetValuestring(sett_jsons->mqtt.client, sett->mqtt.client);
  cJSON_SetValuestring(sett_jsons->mqtt.user, sett->mqtt.user);
  cJSON_SetValuestring(sett_jsons->mqtt.pswd, sett->mqtt.pswd);
  cJSON_SetValuestring(sett_jsons->mqtt.topic, sett->mqtt.topic);

  cJSON_PrintPreallocated(sett_jsons->mqtt.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_logic_json_data(void){
  t_icr425_setings* sett = controller_icr425_sett_data();
  // bool tmp_bool = false;

  controller_icr425_get_settings_data_hw(1000);
  if (sett != NULL)
  {
    cJSON_SetIntValue(sett_logic_jsons->t, sett->protect.t);
    cJSON_SetIntValue(sett_logic_jsons->t_on, sett->protect.t_on);
    cJSON_SetBoolValue(sett_logic_jsons->trig, (sett->protect.trigger != 0));
  }
  
  cJSON_PrintPreallocated(sett_logic_jsons->root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_logic_alrmx_json_data(uint8_t no){
  t_icr425_setings* sett = controller_icr425_sett_data();

  controller_icr425_get_settings_data_hw(1000);
  if (sett != NULL)
  {
    cJSON_SetValuestring(sett_logic_jsons->alrm[no].relay, str_settings_relay_type[sett->protect.alrm[no].rel_type]);
    cJSON_SetIntValue(sett_logic_jsons->alrm[no].R, sett->protect.alrm[no].res);
  }

  cJSON_PrintPreallocated(sett_logic_jsons->alrm[no].root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_logic_alrm1_json_data(void){
  return get_sett_logic_alrmx_json_data(0);
}

char *get_sett_logic_alrm2_json_data(void){
  return get_sett_logic_alrmx_json_data(1);
}

char *get_sett_wnw_json_data(void){
  t_icr425_setings* sett = controller_icr425_sett_data();

  controller_icr425_get_settings_data_hw(1000);
  if (sett != NULL)
  {
    cJSON_SetIntValue(sett_wnw->id, (sett != NULL) ? sett->rs485.id : 1);
    cJSON_SetValuestring(sett_wnw->parity, str_settings_rs485_parity[sett->rs485.parity]);
    cJSON_SetIntValue(sett_wnw->speed, val_settings_rs485_baudrate[sett->rs485.bitrate]);
  }

  cJSON_PrintPreallocated(sett_wnw->root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_mdb_json_data(void){
  t_settings* sett = settings_get();

  cJSON_SetIntValue(sett_jsons->mdb.port, sett->mdb.port);
  cJSON_SetIntValue(sett_jsons->mdb.dev_id, sett->mdb.dev_id);

  cJSON_PrintPreallocated(sett_jsons->mdb.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);

  return sett_jsons->json_print_buff;
}

char *get_sett_proto_json_data(void){
  cJSON_PrintPreallocated(sett_jsons->nw.proto, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);
  return sett_jsons->json_print_buff;
}

char *get_sett_sys_json_data(void){
  t_icr425_setings* sett_425 = controller_icr425_sett_data();
  t_settings* sett = settings_get();  
  
  cJSON_SetValuestring(sett_jsons->sys.lang, settings_lang_val_get(sett->lang));
  cJSON_SetIntValue(sett_jsons->sys.Tdisp, sett_425->system.disp_time);
  
  cJSON_PrintPreallocated(sett_jsons->sys.root, sett_jsons->json_print_buff, JSON_MAKER_BUFF_LEN, 0);
  return sett_jsons->json_print_buff;
}

static void json_maker_measure_create(void){
  t_controller_icr425_data* meas = controller_icr425_meas_data();
  measure_jsons->root = cJSON_CreateObject();

  measure_jsons->dev_type = cJSON_AddNumberToObject(measure_jsons->root, json_tag_dev_type, controller_icr425_get_type());
  measure_jsons->Rp = cJSON_AddNumberToObject(measure_jsons->root, json_tag_Rp, meas->Rp);
  measure_jsons->Rn = cJSON_AddNumberToObject(measure_jsons->root, json_tag_Rn, meas->Rn);
  measure_jsons->V = cJSON_AddNumberToObject(measure_jsons->root, json_tag_V, meas->V);
  measure_jsons->events = cJSON_AddNumberToObject(measure_jsons->root, json_tag_events, meas->V);
}

static void json_maker_set_logic_create(void)
{
  t_icr425_setings* sett = controller_icr425_sett_data();
  sett_logic_jsons->root = cJSON_CreateObject();

  sett_logic_jsons->t_on = cJSON_AddNumberToObject(sett_logic_jsons->root, json_tag_t_on, (sett != NULL) ? sett->protect.t_on : 0);
  sett_logic_jsons->t = cJSON_AddNumberToObject(sett_logic_jsons->root, json_tag_t, (sett != NULL) ? sett->protect.t : 0);
  sett_logic_jsons->trig = cJSON_AddBoolToObject(sett_logic_jsons->root, json_tag_trig, (sett != NULL) ? (sett->protect.trigger != 0) : false);
  
  for (size_t i = 0; i < LOGIC_ALRM_CNT; i++)
  {
    sett_logic_jsons->alrm[i].root = cJSON_CreateObject();
    sett_logic_jsons->alrm[i].R = cJSON_AddNumberToObject(sett_logic_jsons->alrm[i].root, json_tag_Rtrig, (sett != NULL) ? sett->protect.alrm[i].res : 0);
    sett_logic_jsons->alrm[i].relay = cJSON_AddStringToObject(sett_logic_jsons->alrm[i].root, json_tag_relay, str_settings_relay_type[(sett != NULL) ? sett->protect.alrm[i].rel_type : 0]);
  }
}

static void json_maker_set_wnw_create(void){
  t_icr425_setings* sett = controller_icr425_sett_data();
  sett_wnw->root = cJSON_CreateObject();

  sett_wnw->id = cJSON_AddNumberToObject(sett_wnw->root, json_tag_id, (sett != NULL) ? sett->rs485.id: 1);
  sett_wnw->parity = cJSON_AddStringToObject(sett_wnw->root, json_tag_parity,str_settings_rs485_parity[(sett != NULL) ? sett->rs485.parity: 0]);
  sett_wnw->speed = cJSON_AddNumberToObject(sett_wnw->root, json_tag_speed, val_settings_rs485_baudrate[(sett != NULL) ? sett->rs485.bitrate: 0]);
}

  // System settings
 //--------------------------------------------------------------------------------------------------
static void json_maker_set_hw_sys_sett(void){
  t_settings* sett = settings_get();
  t_icr425_setings* sett_icr425 = controller_icr425_sett_data();
  
  sett_jsons->sys.root = cJSON_CreateObject();
  sett_jsons->sys.Tdisp = cJSON_AddNumberToObject(sett_jsons->sys.root, json_tag_id_Tdspl,  (sett != NULL) ? sett_icr425->system.disp_time: 0);
 // Language
 //------------------------------------------------- 
  sett_jsons->sys.lang = cJSON_AddStringToObject(sett_jsons->sys.root, json_tag_id_lang, settings_lang_val_get(sett->lang));
}

static void json_maker_esp32_settings_create(void){
  // cJSON *json_array;
  // cJSON *json_arr_ittem;
  // cJSON *json_options;
  t_settings* sett = settings_get();
  
  sett_jsons->auth.root = cJSON_CreateObject();
  sett_jsons->ap.root   = cJSON_CreateObject();
  sett_jsons->nw.root   = cJSON_CreateObject();
  sett_jsons->mqtt.root = cJSON_CreateObject();
  sett_jsons->mdb.root  = cJSON_CreateObject();
 
//--------------------------------------------------------------------------------------------------
// auth
//--------------------------------------------------------------------------------------------------
  sett_jsons->auth.pw = cJSON_AddStringToObject(sett_jsons->auth.root, json_tag_id_pswd, sett->auth.pswd);
//--------------------------------------------------------------------------------------------------
// AP
//--------------------------------------------------------------------------------------------------
  sett_jsons->ap.ssid = cJSON_AddStringToObject(sett_jsons->ap.root, json_tag_id_ssid, sett->ap.ssid);
  sett_jsons->ap.pw =   cJSON_AddStringToObject(sett_jsons->ap.root, json_tag_id_pswd, sett->ap.pswd);
//--------------------------------------------------------------------------------------------------
// nw
//--------------------------------------------------------------------------------------------------
  sett_jsons->nw.enable = cJSON_AddBoolToObject(sett_jsons->nw.root, json_tag_id_enbl, sett->nw_enable);
  sett_jsons->nw.ssid =   cJSON_AddStringToObject(sett_jsons->nw.root, json_tag_id_ssid, sett->nw.ssid);
  sett_jsons->nw.pw =     cJSON_AddStringToObject(sett_jsons->nw.root, json_tag_id_pswd, sett->nw.pswd);
  sett_jsons->nw.proto =  cJSON_AddStringToObject(sett_jsons->nw.root, json_tag_id_proto, settings_protocol_val_get(sett->protocol));
//--------------------------------------------------------------------------------------------------
// mqtt
//--------------------------------------------------------------------------------------------------
  sett_jsons->mqtt.host =   cJSON_AddStringToObject(sett_jsons->mqtt.root, json_tag_id_hst,  sett->mqtt.host);
  sett_jsons->mqtt.port =   cJSON_AddNumberToObject(sett_jsons->mqtt.root, json_tag_id_prt,  sett->mqtt.port);
  sett_jsons->mqtt.client = cJSON_AddStringToObject(sett_jsons->mqtt.root, json_tag_id_clnt, sett->mqtt.client);
  sett_jsons->mqtt.user =   cJSON_AddStringToObject(sett_jsons->mqtt.root, json_tag_id_usr,  sett->mqtt.user);
  sett_jsons->mqtt.pswd =   cJSON_AddStringToObject(sett_jsons->mqtt.root, json_tag_id_pswd, sett->mqtt.pswd);
  sett_jsons->mqtt.topic =  cJSON_AddStringToObject(sett_jsons->mqtt.root, json_tag_id_tpc,  sett->mqtt.topic);
//--------------------------------------------------------------------------------------------------
// mdb
//--------------------------------------------------------------------------------------------------
  sett_jsons->mdb.port =   cJSON_AddNumberToObject(sett_jsons->mdb.root, json_tag_id_prt, sett->mdb.port);
  sett_jsons->mdb.dev_id = cJSON_AddNumberToObject(sett_jsons->mdb.root, json_tag_id_id,  sett->mdb.dev_id);
 //--------------------------------------------------------------------------------------------------

}

void json_maker_init(void){

  ESP_LOGI(TAG, "Start");

  measure_jsons = (t_measure_jsons*) malloc(sizeof(t_measure_jsons));
  sett_logic_jsons = (t_sett_logic_jsons*) malloc(sizeof(t_sett_logic_jsons));
  sett_wnw = (t_sett_wnw_jsons*) malloc(sizeof(t_sett_logic_jsons));
  sett_jsons = (t_sett_jsons*) malloc(sizeof(t_sett_jsons));

  sett_jsons->json_print_buff = malloc(JSON_MAKER_BUFF_LEN);
  
  if( (sett_jsons == NULL) \
     ||(sett_jsons->json_print_buff == NULL)){
    ESP_LOGE(TAG, "memory");
    return;
  }

  json_mutex = xSemaphoreCreateMutex();

  json_maker_measure_create();
  json_maker_esp32_settings_create();
  json_maker_set_hw_sys_sett();
  json_maker_set_logic_create();
  json_maker_set_wnw_create();
 
  ESP_LOGI(TAG, "Done");

}
