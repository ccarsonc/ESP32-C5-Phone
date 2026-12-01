#include "messenger_identity.h"
#include "nvs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
static int32_t active_id;
static portMUX_TYPE identity_lock = portMUX_INITIALIZER_UNLOCKED;
int32_t messenger_identity_get(void){
    portENTER_CRITICAL(&identity_lock);
    int32_t id=active_id;
    portEXIT_CRITICAL(&identity_lock);
    if(id>0)return id;
    nvs_handle_t h;
    int32_t loaded=2;
    esp_err_t err=nvs_open("msg_identity",NVS_READONLY,&h);
    if(err==ESP_OK){
        err=nvs_get_i32(h,"local_id",&loaded);
        nvs_close(h);
    }
    if(err==ESP_ERR_NVS_NOT_INITIALIZED)return 2;
    if(err!=ESP_OK || loaded<=0)loaded=2;
    portENTER_CRITICAL(&identity_lock);
    if(active_id<=0)active_id=loaded;
    id=active_id;
    portEXIT_CRITICAL(&identity_lock);
    return id;
}
esp_err_t messenger_identity_save(int32_t id){
    if(id<=0)return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err=nvs_open("msg_identity",NVS_READWRITE,&h);
    if(err!=ESP_OK)return err;
    err=nvs_set_i32(h,"local_id",id);
    if(err==ESP_OK)err=nvs_commit(h);
    nvs_close(h);
    return err;
}
