#include "my_bluetooth.h"
#include "bt_manager.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs_adv.h"
#include "host/ble_att.h"
#include "os/os_mbuf.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

extern esp_err_t mybt_sd_mount(void);
extern const char *mybt_sd_root(void);
extern bool mybt_sd_mounted(void);

#define PEERS_MAX 12
#define NAME_MAX_BT 64
#define FILE_PAGE_SIZE 12
#define PATH_CAP 160
#define MAX_FILE_BYTES (16u * 1024u * 1024u)
#define PACKET_MAX 244
#define INVALID_CONN UINT16_MAX
#define OP_WAIT (-10000)
#define RX_WINDOW_US (120LL * 1000000)
#define IO_TIMEOUT_US (30LL * 1000000)
#define BG 0x101827
#define PANEL 0x202C3E
#define BLUE 0x2563EB
#define WHITE 0xFFFFFF
#define GRAY 0xA7B7CB
static const char *TAG = "MY_BT";

/* UUID: 74f10001-2e4a-4c10-a11b-59424c425431 (service),
 *       74f10002-2e4a-4c10-a11b-59424c425431 (write characteristic). */
static const ble_uuid128_t service_uuid = BLE_UUID128_INIT(
    0x31,0x54,0x42,0x4c,0x42,0x59,0x1b,0xa1,0x10,0x4c,0x4a,0x2e,0x01,0x00,0xf1,0x74);
static const ble_uuid128_t data_uuid = BLE_UUID128_INIT(
    0x31,0x54,0x42,0x4c,0x42,0x59,0x1b,0xa1,0x10,0x4c,0x4a,0x2e,0x02,0x00,0xf1,0x74);

enum { CMD_BEGIN=1, CMD_NAME=2, CMD_OPEN=3, CMD_DATA=4, CMD_END=5 };
enum { M_IDLE, M_SCAN, M_ADVERTISE, M_RECEIVE, M_RX_DONE,
       M_CONNECT, M_MTU, M_DISCOVER, M_SEND, M_SUCCESS, M_ERROR };
enum { S_BEGIN, S_NAME, S_OPEN, S_DATA, S_END, S_FINISHED };

typedef struct {
    ble_addr_t addr;
    int8_t rssi;
    bool share;
    char name[24];
} peer_t;

/* Only a small bounded scan list; never retain entire advertisements. */
static peer_t peers[PEERS_MAX];
static unsigned peer_count;
static unsigned peer_revision;
static portMUX_TYPE peer_lock = portMUX_INITIALIZER_UNLOCKED;
static atomic_int mode;
static atomic_uint epoch;
static atomic_uint conn_handle = INVALID_CONN;
static atomic_uint data_handle;
static atomic_int op_result;
static atomic_int last_error;
static atomic_uint progress_bytes, total_bytes;
static atomic_uint receive_pin;
static atomic_uint last_activity_tick;
static SemaphoreHandle_t rx_lock;

/* RX is owned by the host callback and protected by rx_lock. TX is owned
 * exclusively by the LVGL/application task. One transfer at a time. */
static FILE *rx_file, *tx_file;
static char rx_name[NAME_MAX_BT+1];
static char rx_temp[PATH_CAP], rx_final[PATH_CAP];
static unsigned rx_name_len, rx_bad_pin;
static bool rx_begun;
static uint32_t rx_crc, rx_size, rx_written;
static uint32_t tx_crc, tx_size, tx_read, tx_pin;
static unsigned tx_name_pos;
static int tx_stage;
static char tx_name[NAME_MAX_BT+1];
/* Shared stdio buffer is safe because the app never sends and receives together. */
static char file_buffer[256];
static int64_t deadline;

/* UI state; not touched by NimBLE callbacks. */
static lv_obj_t *app, *status_label, *selection_label, *list, *pin_dialog;
static lv_obj_t *pin_entry, *pin_keyboard, *send_button, *next_button;
static lv_timer_t *timer;
static void (*go_back)(void);
static bool show_files;
static unsigned file_page, shown_revision;
static bool more_files, peer_selected;
static ble_addr_t selected_peer;
static char selected_name[24], selected_file[NAME_MAX_BT+1];
static char notice[112];
static int last_ui_mode = -1;

static void activity(void) { atomic_store(&last_activity_tick, (unsigned)xTaskGetTickCount()); }
static bool is_current(void *arg) { return (unsigned)(uintptr_t)arg == atomic_load(&epoch); }
static void *new_epoch(void) { return (void *)(uintptr_t)(atomic_fetch_add(&epoch, 1)+1); }
static void *current_epoch(void) { return (void *)(uintptr_t)atomic_load(&epoch); }
static void fail(int err) { atomic_store(&last_error, err); atomic_store(&mode, M_ERROR); }
static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static void write_u32(uint8_t *p, uint32_t v) {
    for (unsigned i=0; i<4; ++i) p[i]=(uint8_t)(v>>(i*8));
}
static uint32_t crc_update(uint32_t c, const uint8_t *p, size_t n) {
    while (n--) { c ^= *p++; for (unsigned i=0;i<8;++i) c=(c>>1)^((c&1)?0xedb88320u:0); }
    return c;
}
static bool name_char(unsigned char c) {
    return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'||c==' ';
}
static bool valid_name(const char *s) {
    size_t n=strlen(s);
    if (!n || n>NAME_MAX_BT || s[0]=='.' || s[0]==' ' || s[n-1]=='.' || s[n-1]==' ') return false;
    for (size_t i=0;i<n;++i) if (!name_char((unsigned char)s[i])) return false;
    return true;
}
static bool share_path(char *out, size_t cap, const char *name) {
    int n = name ? snprintf(out,cap,"%s/btshare/%s",mybt_sd_root(),name)
                 : snprintf(out,cap,"%s/btshare",mybt_sd_root());
    return n>=0 && (size_t)n<cap;
}
static esp_err_t ensure_folder(void) {
    esp_err_t err=mybt_sd_mount();
    if(err!=ESP_OK) return err;
    char dir[PATH_CAP]; struct stat st;
    if(!share_path(dir,sizeof(dir),NULL)) return ESP_ERR_INVALID_SIZE;
    if(mkdir(dir,0775)!=0 && errno!=EEXIST) return ESP_FAIL;
    if(stat(dir,&st)!=0 || !S_ISDIR(st.st_mode)) return ESP_FAIL;
    return ESP_OK;
}
static bool path_absent(const char *p) {
    struct stat st;
    return stat(p,&st)!=0 && errno==ENOENT;
}
static void abort_rx_locked(void) {
    if(rx_file) { fclose(rx_file); rx_file=NULL; }
    if(rx_temp[0]) { if(mybt_sd_mounted()) unlink(rx_temp); rx_temp[0]=0; }
    rx_final[0]=rx_name[0]=0;
    rx_begun=false; rx_name_len=0; rx_size=rx_written=0;
}
static void abort_rx(void) {
    if(!rx_lock) return;
    xSemaphoreTake(rx_lock,portMAX_DELAY);
    abort_rx_locked();
    xSemaphoreGive(rx_lock);
}
static void close_tx(void) { if(tx_file) { fclose(tx_file); tx_file=NULL; } }

bool my_bluetooth_busy(void) {
    int m=atomic_load(&mode);
    return m==M_ADVERTISE || m==M_RECEIVE || m==M_RX_DONE || m==M_CONNECT || m==M_MTU || m==M_DISCOVER || m==M_SEND;
}
/* Application task only. Invalidate callbacks before cancelling the GAP operation. */
void my_bluetooth_stop(void) {
    int m=atomic_exchange(&mode,M_IDLE);
    atomic_fetch_add(&epoch,1);
    unsigned h=atomic_exchange(&conn_handle,INVALID_CONN);
    abort_rx(); close_tx();
    atomic_store(&receive_pin,0);
    if(!bt_manager_ready()) return;
    if(m==M_SCAN || m==M_ERROR) (void)ble_gap_disc_cancel();
    if(m==M_ADVERTISE || m==M_ERROR) (void)ble_gap_adv_stop();
    if(m==M_CONNECT || m==M_ERROR) (void)ble_gap_conn_cancel();
    if(h!=INVALID_CONN) (void)ble_gap_terminate((uint16_t)h,BLE_ERR_REM_USER_CONN_TERM);
}
/* Called on host reset, not from LVGL. No host APIs or UI calls here. */
void my_bluetooth_host_reset(void) {
    atomic_fetch_add(&epoch,1);
    atomic_store(&conn_handle,INVALID_CONN);
    atomic_store(&receive_pin,0);
    if(atomic_load(&mode)!=M_IDLE) fail(-1);
    abort_rx();
}

/* Receiver: short GATT writes with response, explicit BEGIN/NAME/OPEN/DATA/END.
 * Each chunk is acknowledged only after it has been accepted by stdio. */
static int gatt_access(uint16_t conn, uint16_t attr,
                       struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)attr; (void)arg;
    if(ctxt->op!=BLE_GATT_ACCESS_OP_WRITE_CHR || !rx_lock) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    uint16_t n=OS_MBUF_PKTLEN(ctxt->om);
    uint8_t p[PACKET_MAX]; uint16_t copied=0;
    if(n==0 || n>sizeof(p) || ble_hs_mbuf_to_flat(ctxt->om,p,sizeof(p),&copied)!=0 || copied!=n)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    xSemaphoreTake(rx_lock,portMAX_DELAY);
    int rc=BLE_ATT_ERR_UNLIKELY;
    bool fatal=false;
    if(atomic_load(&mode)!=M_RECEIVE || atomic_load(&conn_handle)!=conn) {
        rc=BLE_ATT_ERR_WRITE_NOT_PERMITTED; goto out;
    }
    if(!mybt_sd_mounted()) { fatal=true; goto out; }
    switch(p[0]) {
    case CMD_BEGIN:
        if(n!=9 || rx_begun) break;
        if(read_u32(p+1)!=atomic_load(&receive_pin)) {
            rc=BLE_ATT_ERR_WRITE_NOT_PERMITTED;
            if(++rx_bad_pin>=3) fatal=true;
            break;
        }
        rx_size=read_u32(p+5);
        if(rx_size>MAX_FILE_BYTES) { rc=BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN; fatal=true; break; }
        rx_begun=true; rx_name_len=rx_written=0; rx_name[0]=0; rx_crc=0xffffffffu;
        atomic_store(&total_bytes,rx_size); atomic_store(&progress_bytes,0);
        rc=0; break;
    case CMD_NAME:
        if(!rx_begun || rx_file || n<2 || rx_name_len+n-1>NAME_MAX_BT) break;
        for(unsigned i=1;i<n;++i) if(!name_char(p[i])) { fatal=true; goto out; }
        memcpy(rx_name+rx_name_len,p+1,n-1); rx_name_len+=n-1; rx_name[rx_name_len]=0;
        rc=0; break;
    case CMD_OPEN: {
        if(!rx_begun || rx_file || n!=1 || !valid_name(rx_name)) break;
        if(!share_path(rx_final,sizeof(rx_final),rx_name) || !path_absent(rx_final)) { fatal=true; break; }
        char tmp[16]; bool found=false;
        for(unsigned i=0;i<8;++i) {
            snprintf(tmp,sizeof(tmp),"B%07lX.TMP",(unsigned long)(esp_random()&0xfffffffu));
            if(share_path(rx_temp,sizeof(rx_temp),tmp) && path_absent(rx_temp) && strcmp(rx_temp,rx_final)!=0) { found=true; break; }
        }
        if(!found) { rx_temp[0]=0; fatal=true; break; }
        rx_file=fopen(rx_temp,"wb");
        if(!rx_file) { rx_temp[0]=0; fatal=true; break; }
        (void)setvbuf(rx_file,file_buffer,_IOFBF,sizeof(file_buffer));
        rc=0; break;
    }
    case CMD_DATA:
        if(!rx_file || n<2 || (uint32_t)(n-1)>rx_size-rx_written) break;
        if(fwrite(p+1,1,n-1,rx_file)!=(size_t)(n-1)) { fatal=true; break; }
        rx_crc=crc_update(rx_crc,p+1,n-1); rx_written+=n-1;
        atomic_store(&progress_bytes,rx_written); rc=0; break;
    case CMD_END: {
        if(!rx_file || n!=5 || rx_written!=rx_size || read_u32(p+1)!=(rx_crc^0xffffffffu)) { fatal=true; break; }
        bool ok=fflush(rx_file)==0;
        if(fclose(rx_file)!=0) ok=false;
        rx_file=NULL;
        if(!ok || !path_absent(rx_final) || rename(rx_temp,rx_final)!=0) { fatal=true; break; }
        rx_temp[0]=0; rx_begun=false;
        atomic_store(&mode,M_RX_DONE); atomic_store(&receive_pin,0);
        rc=0; break;
    }
    default: break;
    }
    if(rc==0) activity();
out:
    if(fatal) { abort_rx_locked(); fail(-2); }
    xSemaphoreGive(rx_lock);
    return rc;
}
static const struct ble_gatt_chr_def chars[] = {
    { .uuid=&data_uuid.u, .access_cb=gatt_access, .flags=BLE_GATT_CHR_F_WRITE }, {0}
};
static const struct ble_gatt_svc_def services[] = {
    { .type=BLE_GATT_SVC_TYPE_PRIMARY, .uuid=&service_uuid.u, .characteristics=chars }, {0}
};
esp_err_t my_bluetooth_register_service(void) {
    if(!rx_lock) rx_lock=xSemaphoreCreateMutex();
    if(!rx_lock) return ESP_ERR_NO_MEM;
    int rc=ble_gatts_count_cfg(services);
    if(!rc) rc=ble_gatts_add_svcs(services);
    if(rc) ESP_LOGE(TAG,"GATT register: %d",rc);
    return rc ? ESP_FAIL : ESP_OK;
}

static int scan_event(struct ble_gap_event *e, void *arg) {
    if(!is_current(arg)) return 0;
    if(e->type==BLE_GAP_EVENT_DISC_COMPLETE) {
        if(atomic_load(&mode)==M_SCAN) atomic_store(&mode,M_IDLE);
        return 0;
    }
    if(e->type!=BLE_GAP_EVENT_DISC || atomic_load(&mode)!=M_SCAN) return 0;
    struct ble_hs_adv_fields f={0};
    if(ble_hs_adv_parse_fields(&f,e->disc.data,e->disc.length_data)!=0) return 0;
    peer_t p={.addr=e->disc.addr,.rssi=e->disc.rssi};
    for(unsigned i=0;i<f.num_uuids128;++i) if(ble_uuid_cmp(&f.uuids128[i].u,&service_uuid.u)==0) p.share=true;
    if(f.name && f.name_len) {
        unsigned n=f.name_len; if(n>=sizeof(p.name)) n=sizeof(p.name)-1;
        for(unsigned i=0;i<n;++i) p.name[i]=(f.name[i]>=32 && f.name[i]<127)?(char)f.name[i]:'?';
    }
    portENTER_CRITICAL(&peer_lock);
    unsigned i;
    for(i=0;i<peer_count;++i) if(peers[i].addr.type==p.addr.type && !memcmp(peers[i].addr.val,p.addr.val,6)) break;
    if(i==peer_count && i<PEERS_MAX) peer_count++;
    else if(i==PEERS_MAX && p.share) {
        for(i=0;i<PEERS_MAX;++i) if(!peers[i].share) break;
    }
    if(i<PEERS_MAX) {
        bool same=peers[i].addr.type==p.addr.type && !memcmp(peers[i].addr.val,p.addr.val,6);
        if(same) { p.share|=peers[i].share; if(!p.name[0]) memcpy(p.name,peers[i].name,sizeof(p.name)); }
        peers[i]=p; peer_revision++;
    }
    portEXIT_CRITICAL(&peer_lock);
    return 0;
}
static int receive_event(struct ble_gap_event *e, void *arg) {
    if(!is_current(arg)) {
        if(e->type==BLE_GAP_EVENT_CONNECT && !e->connect.status)
            (void)ble_gap_terminate(e->connect.conn_handle,BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }
    if(e->type==BLE_GAP_EVENT_CONNECT) {
        if(e->connect.status) { fail(e->connect.status); return 0; }
        atomic_store(&conn_handle,e->connect.conn_handle);
        atomic_store(&mode,M_RECEIVE); activity();
    } else if(e->type==BLE_GAP_EVENT_DISCONNECT) {
        atomic_store(&conn_handle,INVALID_CONN);
        bool done=atomic_load(&mode)==M_RX_DONE;
        abort_rx();
        if(done) atomic_store(&mode,M_SUCCESS);
        else if(atomic_load(&mode)!=M_ERROR) fail(e->disconnect.reason);
    } else if(e->type==BLE_GAP_EVENT_ADV_COMPLETE && atomic_load(&mode)==M_ADVERTISE) {
        fail(e->adv_complete.reason);
    }
    return 0;
}
static int mtu_cb(uint16_t conn,const struct ble_gatt_error *err,uint16_t mtu,void *arg) {
    (void)conn; (void)err; (void)mtu;
    /* Even if MTU exchange fails, default MTU 23 is usable. */
    if(is_current(arg)) atomic_store(&op_result,0);
    return 0;
}
static int discover_cb(uint16_t conn,const struct ble_gatt_error *err,const struct ble_gatt_chr *chr,void *arg) {
    (void)conn;
    if(!is_current(arg)) return 0;
    if(err->status==0 && chr) {
        if(chr->properties & BLE_GATT_CHR_PROP_WRITE) atomic_store(&data_handle,chr->val_handle);
    } else if(err->status==BLE_HS_EDONE) {
        atomic_store(&op_result,atomic_load(&data_handle)?0:BLE_HS_ENOENT);
    } else atomic_store(&op_result,err->status);
    return 0;
}
static int write_cb(uint16_t conn,const struct ble_gatt_error *err,struct ble_gatt_attr *attr,void *arg) {
    (void)conn; (void)attr;
    if(is_current(arg)) atomic_store(&op_result,err->status);
    return 0;
}
static int send_event(struct ble_gap_event *e, void *arg) {
    if(!is_current(arg)) {
        if(e->type==BLE_GAP_EVENT_CONNECT && !e->connect.status)
            (void)ble_gap_terminate(e->connect.conn_handle,BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }
    if(e->type==BLE_GAP_EVENT_CONNECT) {
        if(e->connect.status) { fail(e->connect.status); return 0; }
        atomic_store(&conn_handle,e->connect.conn_handle);
        atomic_store(&op_result,0); atomic_store(&mode,M_MTU); activity();
    } else if(e->type==BLE_GAP_EVENT_DISCONNECT) {
        atomic_store(&conn_handle,INVALID_CONN);
        if(atomic_load(&mode)!=M_SUCCESS && atomic_load(&mode)!=M_ERROR) fail(e->disconnect.reason);
    }
    return 0;
}

static void say(const char *s) { snprintf(notice,sizeof(notice),"%s",s?s:""); }
static bool require_ble(void) {
    if(!bt_manager_enabled()) { esp_err_t e=bt_manager_set_enabled(true); if(e!=ESP_OK) { say(esp_err_to_name(e)); return false; } }
    if(!bt_manager_ready()) { say("Bluetooth starting; tap again when ready"); return false; }
    return true;
}
static bool require_sd(void) {
    esp_err_t err=ensure_folder();
    if(err!=ESP_OK) { snprintf(notice,sizeof(notice),"SD /btshare: %s",esp_err_to_name(err)); return false; }
    return true;
}
static void start_scan(void) {
    if(my_bluetooth_busy() || !require_ble()) return;
    my_bluetooth_stop();
    portENTER_CRITICAL(&peer_lock); peer_count=0; memset(peers,0,sizeof(peers)); peer_revision++; portEXIT_CRITICAL(&peer_lock);
    peer_selected=false; show_files=false; shown_revision=UINT32_MAX; say("");
    uint8_t own;
    int rc=ble_hs_id_infer_auto(0,&own);
    if(rc) { fail(rc); return; }
    struct ble_gap_disc_params p={0}; p.passive=0; p.filter_duplicates=1; p.itvl=0x50; p.window=0x30;
    void *arg=new_epoch(); atomic_store(&mode,M_SCAN);
    rc=ble_gap_disc(own,10000,&p,scan_event,arg);
    if(rc) fail(rc);
}
static void start_receive(void) {
    if(my_bluetooth_busy() || !require_ble() || !require_sd()) return;
    my_bluetooth_stop(); say("");
    uint8_t own;
    int rc=ble_hs_id_infer_auto(0,&own);
    if(rc) { fail(rc); return; }
    struct ble_hs_adv_fields f={0};
    f.flags=BLE_HS_ADV_F_DISC_GEN|BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128=&service_uuid; f.num_uuids128=1; f.uuids128_is_complete=1;
    f.name=(const uint8_t *)"MyBT"; f.name_len=4; f.name_is_complete=1;
    rc=ble_gap_adv_set_fields(&f); if(rc) { fail(rc); return; }
    struct ble_gap_adv_params p={0}; p.conn_mode=BLE_GAP_CONN_MODE_UND; p.disc_mode=BLE_GAP_DISC_MODE_GEN;
    xSemaphoreTake(rx_lock,portMAX_DELAY); rx_bad_pin=0; xSemaphoreGive(rx_lock);
    atomic_store(&receive_pin,100000u+esp_random()%900000u);
    atomic_store(&progress_bytes,0); atomic_store(&total_bytes,0);
    void *arg=new_epoch(); atomic_store(&mode,M_ADVERTISE);
    deadline=esp_timer_get_time()+RX_WINDOW_US;
    rc=ble_gap_adv_start(own,NULL,120000,&p,receive_event,arg);
    if(rc) fail(rc);
}
static void start_send(uint32_t pin) {
    if(my_bluetooth_busy() || !peer_selected || !valid_name(selected_file) || !require_ble() || !require_sd()) return;
    my_bluetooth_stop(); say("");
    char path[PATH_CAP]; struct stat st;
    if(!share_path(path,sizeof(path),selected_file) || stat(path,&st)!=0 || !S_ISREG(st.st_mode) || st.st_size<0 || (uint64_t)st.st_size>MAX_FILE_BYTES) { say("Invalid file or larger than 16 MiB"); return; }
    tx_file=fopen(path,"rb"); if(!tx_file) { say("Cannot open selected file"); return; }
    (void)setvbuf(tx_file,file_buffer,_IOFBF,sizeof(file_buffer));
    snprintf(tx_name,sizeof(tx_name),"%s",selected_file);
    tx_size=(uint32_t)st.st_size; tx_pin=pin; tx_crc=0xffffffffu; tx_read=tx_name_pos=0; tx_stage=S_BEGIN;
    atomic_store(&total_bytes,tx_size); atomic_store(&progress_bytes,0); atomic_store(&data_handle,0);
    uint8_t own; int rc=ble_hs_id_infer_auto(0,&own);
    if(rc) { close_tx(); fail(rc); return; }
    void *arg=new_epoch(); atomic_store(&mode,M_CONNECT);
    deadline=esp_timer_get_time()+IO_TIMEOUT_US;
    rc=ble_gap_connect(own,&selected_peer,10000,NULL,send_event,arg);
    if(rc) { close_tx(); fail(rc); }
}
/* Send one bounded write per acknowledgement, driven by the UI timer. */
static void send_step(void) {
    int m=atomic_load(&mode);
    if(m==M_CONNECT) { if(esp_timer_get_time()>deadline) fail(BLE_HS_ETIMEOUT); return; }
    if(m!=M_MTU && m!=M_DISCOVER && m!=M_SEND) return;
    unsigned h=atomic_load(&conn_handle);
    if(h==INVALID_CONN || !tx_file || !mybt_sd_mounted()) { fail(-3); return; }
    int result=atomic_load(&op_result);
    if(result==OP_WAIT) { if(esp_timer_get_time()>deadline) fail(BLE_HS_ETIMEOUT); return; }
    if(result) { fail(result); return; }
    deadline=esp_timer_get_time()+IO_TIMEOUT_US;
    int rc=0;
    /* M_MTU starts exchange; M_DISCOVER runs after its callback. */
    if(m==M_MTU) {
        atomic_store(&mode,M_DISCOVER); atomic_store(&op_result,OP_WAIT);
        rc=ble_gattc_exchange_mtu((uint16_t)h,mtu_cb,current_epoch());
        if(rc) atomic_store(&op_result,0); /* fallback to default MTU */
        return;
    }
    if(m==M_DISCOVER) {
        atomic_store(&mode,M_SEND); atomic_store(&op_result,OP_WAIT);
        rc=ble_gattc_disc_chrs_by_uuid((uint16_t)h,1,0xffff,&data_uuid.u,discover_cb,current_epoch());
        if(rc) fail(rc);
        return;
    }
    if(!atomic_load(&data_handle)) { fail(BLE_HS_ENOENT); return; }
    if(tx_stage==S_FINISHED) {
        close_tx(); atomic_store(&mode,M_SUCCESS);
        return;
    }
    uint16_t mtu=ble_att_mtu((uint16_t)h);
    size_t cap=mtu>3 ? mtu-3 : 20; if(cap>PACKET_MAX) cap=PACKET_MAX;
    if(cap<9) { fail(-3); return; }
    uint8_t p[PACKET_MAX]; size_t n=1;
    switch(tx_stage) {
    case S_BEGIN: p[0]=CMD_BEGIN; write_u32(p+1,tx_pin); write_u32(p+5,tx_size); n=9; tx_stage=S_NAME; break;
    case S_NAME: {
        size_t left=strlen(tx_name)-tx_name_pos, take=left<cap-1?left:cap-1;
        p[0]=CMD_NAME; memcpy(p+1,tx_name+tx_name_pos,take); n+=take; tx_name_pos+=take;
        if(tx_name_pos==strlen(tx_name)) tx_stage=S_OPEN;
        break;
    }
    case S_OPEN: p[0]=CMD_OPEN; tx_stage=tx_size?S_DATA:S_END; break;
    case S_DATA: {
        size_t left=tx_size-tx_read, take=left<cap-1?left:cap-1;
        p[0]=CMD_DATA;
        if(fread(p+1,1,take,tx_file)!=take) { fail(-3); return; }
        n+=take; tx_crc=crc_update(tx_crc,p+1,take); tx_read+=take;
        atomic_store(&progress_bytes,tx_read); if(tx_read==tx_size) tx_stage=S_END; break;
    }
    case S_END: p[0]=CMD_END; write_u32(p+1,tx_crc^0xffffffffu); n=5; tx_stage=S_FINISHED; break;
    default: fail(-3); return;
    }
    atomic_store(&op_result,OP_WAIT);
    rc=ble_gattc_write_flat((uint16_t)h,(uint16_t)atomic_load(&data_handle),p,(uint16_t)n,write_cb,current_epoch());
    if(rc) fail(rc);
}

/* ---------------- LVGL application ---------------- */
static peer_t displayed_peers[PEERS_MAX];
static unsigned displayed_count;
static bool receiving;
static lv_obj_t *prev_button;
static int64_t next_ui_update;

static lv_obj_t *panel(lv_obj_t *parent,int x,int y,int w,int h,uint32_t color) {
    lv_obj_t *o=lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o,x,y); lv_obj_set_size(o,w,h);
    lv_obj_set_style_bg_color(o,lv_color_hex(color),0);
    lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
    lv_obj_remove_flag(o,LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *label(lv_obj_t *parent,const char *s,int x,int y,int w,uint32_t color) {
    lv_obj_t *l=lv_label_create(parent);
    lv_label_set_text(l,s); lv_obj_set_pos(l,x,y); lv_obj_set_width(l,w);
    lv_obj_set_style_text_color(l,lv_color_hex(color),0);
    lv_obj_set_style_text_font(l,&lv_font_montserrat_12,0);
    lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
    lv_obj_remove_flag(l,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return l;
}
static lv_obj_t *button(lv_obj_t *parent,const char *s,int x,int y,int w,int h,lv_event_cb_t cb,void *ud) {
    lv_obj_t *b=lv_button_create(parent);
    lv_obj_set_pos(b,x,y); lv_obj_set_size(b,w,h);
    lv_obj_set_style_bg_color(b,lv_color_hex(BLUE),0);
    lv_obj_set_style_bg_color(b,lv_color_hex(PANEL),LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(b,lv_color_hex(0x0F766E),LV_STATE_CHECKED);
    lv_obj_set_style_radius(b,6,0);
    lv_obj_set_style_pad_all(b,0,0);
    lv_obj_set_style_shadow_width(b,0,0);
    lv_obj_t *l=label(b,s,0,0,w-8,WHITE);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_label_set_long_mode(l,LV_LABEL_LONG_CLIP);
    lv_obj_center(l);
    if(cb) lv_obj_add_event_cb(b,cb,LV_EVENT_CLICKED,ud);
    return b;
}
static void set_disabled(lv_obj_t *o,bool disabled) {
    if(!o) return;
    if(disabled) lv_obj_add_state(o,LV_STATE_DISABLED);
    else lv_obj_remove_state(o,LV_STATE_DISABLED);
}
static void format_address(char *out,size_t len,const ble_addr_t *a) {
    snprintf(out,len,"%02X:%02X:%02X:%02X:%02X:%02X",a->val[5],a->val[4],a->val[3],a->val[2],a->val[1],a->val[0]);
}
static void update_selection(void) {
    if(!selection_label) return;
    lv_label_set_text_fmt(selection_label,"Device: %s\nFile: %s",peer_selected?selected_name:"None",selected_file[0]?selected_file:"None");
    set_disabled(send_button,my_bluetooth_busy() || !peer_selected || !selected_file[0]);
    set_disabled(prev_button,!show_files || file_page==0 || my_bluetooth_busy());
    set_disabled(next_button,!show_files || !more_files || my_bluetooth_busy());
}
static void select_peer_cb(lv_event_t *e) {
    unsigned i=(unsigned)(uintptr_t)lv_event_get_user_data(e);
    if(my_bluetooth_busy() || i>=displayed_count) return;
    peer_t *p=&displayed_peers[i];
    if(!p->share) { say("This device does not advertise MyBT sharing"); return; }
    selected_peer=p->addr; peer_selected=true;
    if(p->name[0]) snprintf(selected_name,sizeof(selected_name),"%.16s %02X%02X",p->name,p->addr.val[1],p->addr.val[0]);
    else format_address(selected_name,sizeof(selected_name),&p->addr);
    for(uint32_t j=0;j<lv_obj_get_child_count(list);++j) lv_obj_remove_state(lv_obj_get_child(list,(int32_t)j),LV_STATE_CHECKED);
    lv_obj_add_state(lv_event_get_target(e),LV_STATE_CHECKED);
    say("Device selected. Choose Files, then Send"); update_selection();
}
static void render_peers(void) {
    unsigned revision;
    portENTER_CRITICAL(&peer_lock);
    revision=peer_revision;
    if(revision==shown_revision) { portEXIT_CRITICAL(&peer_lock); return; }
    displayed_count=peer_count; memcpy(displayed_peers,peers,peer_count*sizeof(peer_t));
    portEXIT_CRITICAL(&peer_lock);
    shown_revision=revision;
    lv_obj_clean(list);
    if(!displayed_count) {
        label(list,atomic_load(&mode)==M_SCAN?"Searching for BLE devices...":"No devices found. Tap Scan.",0,0,208,GRAY);
        return;
    }
    for(unsigned i=0;i<displayed_count;++i) {
        peer_t *p=&displayed_peers[i]; char addr[18], row[80];
        format_address(addr,sizeof(addr),&p->addr);
        snprintf(row,sizeof(row),"%s%s  %d dBm\n%s",p->share?"[MyBT] ":"",p->name[0]?p->name:"Unknown",(int)p->rssi,addr);
        lv_obj_t *b=button(list,row,0,0,216,44,select_peer_cb,(void *)(uintptr_t)i);
        lv_obj_t *l=lv_obj_get_child(b,0); lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
        if(!p->share) lv_obj_set_style_bg_color(b,lv_color_hex(PANEL),0);
        if(peer_selected && p->addr.type==selected_peer.type && !memcmp(p->addr.val,selected_peer.val,6)) lv_obj_add_state(b,LV_STATE_CHECKED);
    }
}
static void select_file_cb(lv_event_t *e) {
    if(my_bluetooth_busy()) return;
    lv_obj_t *b=lv_event_get_target(e);
    const char *name=lv_label_get_text(lv_obj_get_child(b,0));
    if(!valid_name(name)) return;
    snprintf(selected_file,sizeof(selected_file),"%s",name);
    for(uint32_t j=0;j<lv_obj_get_child_count(list);++j) lv_obj_remove_state(lv_obj_get_child(list,(int32_t)j),LV_STATE_CHECKED);
    lv_obj_add_state(b,LV_STATE_CHECKED);
    say("File selected. Tap Send when ready"); update_selection();
}
static void render_files(void) {
    lv_obj_clean(list); more_files=false;
    char dir[PATH_CAP];
    if(!share_path(dir,sizeof(dir),NULL)) return;
    DIR *d=opendir(dir);
    if(!d) { label(list,"Cannot open SD /btshare",0,0,208,GRAY); return; }
    unsigned seen=0, added=0;
    struct dirent *entry;
    while((entry=readdir(d))!=NULL) {
        const char *name=entry->d_name;
        if(!valid_name(name)) continue;
        /* Do not offer leftover incomplete MyBT receive files. */
        size_t len=strlen(name);
        if(len==12 && name[0]=='B' && !strcmp(name+8,".TMP")) continue;
        char path[PATH_CAP]; struct stat st;
        if(!share_path(path,sizeof(path),name)||stat(path,&st)!=0||!S_ISREG(st.st_mode)||st.st_size<0||(uint64_t)st.st_size>MAX_FILE_BYTES) continue;
        if(seen++ < file_page*FILE_PAGE_SIZE) continue;
        if(added==FILE_PAGE_SIZE) { more_files=true; break; }
        lv_obj_t *b=button(list,name,0,0,216,40,select_file_cb,NULL);
        lv_obj_set_style_bg_color(b,lv_color_hex(PANEL),0);
        if(!strcmp(name,selected_file)) lv_obj_add_state(b,LV_STATE_CHECKED);
        added++;
    }
    closedir(d);
    if(!added) label(list,"No shareable files here.\nCopy files into SD /btshare.",0,0,208,GRAY);
    update_selection();
}
static void scan_cb(lv_event_t *e) { (void)e; if(!my_bluetooth_busy()) start_scan(); }
static void receive_cb(lv_event_t *e) {
    (void)e;
    if(my_bluetooth_busy()) return;
    receiving=true; start_receive();
}
static void files_cb(lv_event_t *e) {
    (void)e;
    if(my_bluetooth_busy()) return;
    my_bluetooth_stop();
    if(!require_sd()) return;
    show_files=true; file_page=0; say("SD /btshare"); render_files();
}
static void prev_cb(lv_event_t *e) { (void)e; if(show_files && file_page && !my_bluetooth_busy()) { --file_page; render_files(); } }
static void next_cb(lv_event_t *e) { (void)e; if(show_files && more_files && !my_bluetooth_busy()) { ++file_page; render_files(); } }
static void stop_cb(lv_event_t *e) {
    (void)e;
    my_bluetooth_stop(); say("Stopped");
    if(show_files && mybt_sd_mounted()) render_files();
    update_selection();
}
static void dismiss_pin(void) {
    if(pin_dialog) { lv_obj_t *d=pin_dialog; pin_dialog=NULL; pin_entry=pin_keyboard=NULL; lv_obj_delete(d); }
}
static void pin_submit(void) {
    if(!pin_entry) return;
    const char *s=lv_textarea_get_text(pin_entry);
    if(strlen(s)!=6) { lv_textarea_set_placeholder_text(pin_entry,"Enter six digits"); return; }
    for(unsigned i=0;i<6;++i) if(s[i]<'0'||s[i]>'9') return;
    uint32_t pin=(uint32_t)strtoul(s,NULL,10);
    dismiss_pin(); receiving=false; start_send(pin);
}
static void pin_event(lv_event_t *e) {
    lv_event_code_t c=lv_event_get_code(e);
    if(c==LV_EVENT_READY) pin_submit();
    else if(c==LV_EVENT_CANCEL) dismiss_pin();
}
static void pin_ok_cb(lv_event_t *e) { (void)e; pin_submit(); }
static void pin_cancel_cb(lv_event_t *e) { (void)e; dismiss_pin(); }
static void send_cb(lv_event_t *e) {
    (void)e;
    if(!peer_selected||!selected_file[0]||my_bluetooth_busy()||pin_dialog) return;
    if(!require_ble()) return;
    pin_dialog=panel(app,0,0,240,320,BG);
    lv_obj_add_flag(pin_dialog,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(pin_dialog);
    label(pin_dialog,"Enter the six-digit code shown\non the receiving MyBT device.",8,14,224,WHITE);
    pin_entry=lv_textarea_create(pin_dialog);
    lv_obj_set_pos(pin_entry,10,62); lv_obj_set_size(pin_entry,220,48);
    lv_textarea_set_one_line(pin_entry,true);
    lv_textarea_set_accepted_chars(pin_entry,"0123456789");
    lv_textarea_set_max_length(pin_entry,6);
    lv_textarea_set_placeholder_text(pin_entry,"000000");
    button(pin_dialog,"Cancel",10,118,104,40,pin_cancel_cb,NULL);
    button(pin_dialog,"Send",126,118,104,40,pin_ok_cb,NULL);
    pin_keyboard=lv_keyboard_create(pin_dialog);
    lv_obj_set_size(pin_keyboard,240,150); lv_obj_set_pos(pin_keyboard,0,170);
    lv_keyboard_set_mode(pin_keyboard,LV_KEYBOARD_MODE_NUMBER);
    lv_keyboard_set_textarea(pin_keyboard,pin_entry);
    lv_obj_add_event_cb(pin_keyboard,pin_event,LV_EVENT_READY,NULL);
    lv_obj_add_event_cb(pin_keyboard,pin_event,LV_EVENT_CANCEL,NULL);
}
static void back_cb(lv_event_t *e) { (void)e; if(go_back) go_back(); }
static const char *error_text(int error) {
    if(error==-1) return "Bluetooth host reset";
    if(error==-2) return "Receive failed: file, size or CRC";
    if(error==-3) return "SD read or connection error";
    if(error==BLE_HS_ETIMEOUT) return "Transfer timed out";
    return "BLE error (check code / receiver / log)";
}
static void update_status(void) {
    if(!status_label) return;
    unsigned done=atomic_load(&progress_bytes), total=atomic_load(&total_bytes);
    int m=atomic_load(&mode);
    switch(m) {
    case M_SCAN: lv_label_set_text(status_label,"Scanning nearby BLE devices..."); break;
    case M_ADVERTISE: lv_label_set_text_fmt(status_label,"Receive code: %06u\nWaiting for sender (2 min)",atomic_load(&receive_pin)); break;
    case M_RECEIVE: lv_label_set_text_fmt(status_label,"Code: %06u  Receiving\n%u / %u bytes",atomic_load(&receive_pin),done,total); break;
    case M_RX_DONE: lv_label_set_text(status_label,"File saved. Finishing transfer..."); break;
    case M_CONNECT: lv_label_set_text(status_label,"Connecting to receiver..."); break;
    case M_MTU: case M_DISCOVER: lv_label_set_text(status_label,"Discovering MyBT service..."); break;
    case M_SEND: lv_label_set_text_fmt(status_label,"Sending: %u / %u bytes",done,total); break;
    default: lv_label_set_text(status_label,notice[0]?notice:bt_manager_status()); break;
    }
    update_selection();
}
static void tick(lv_timer_t *t) {
    (void)t;
    int m=atomic_load(&mode);
    if(m!=M_IDLE && m!=M_ERROR && m!=M_SUCCESS && !bt_manager_ready()) {
        my_bluetooth_stop(); say("Bluetooth turned off / not ready"); m=M_IDLE;
    }
    if(m==M_CONNECT||m==M_MTU||m==M_DISCOVER||m==M_SEND) send_step();
    else if(m==M_ADVERTISE && esp_timer_get_time()>deadline) { my_bluetooth_stop(); say("Receive window expired"); }
    else if(m==M_RECEIVE && (unsigned)((unsigned)xTaskGetTickCount()-atomic_load(&last_activity_tick))>pdMS_TO_TICKS(30000)) { my_bluetooth_stop(); say("Receive timed out"); }
    else if(m==M_RX_DONE && (unsigned)((unsigned)xTaskGetTickCount()-atomic_load(&last_activity_tick))>pdMS_TO_TICKS(2000)) {
        my_bluetooth_stop(); say("File saved to SD /btshare"); if(show_files&&mybt_sd_mounted()) render_files();
    }
    m=atomic_load(&mode);
    if(m==M_ERROR) {
        int err=atomic_load(&last_error);
        ESP_LOGW(TAG,"Transfer / BLE error %d",err);
        my_bluetooth_stop(); snprintf(notice,sizeof(notice),"%s (%d)",error_text(err),err);
    } else if(m==M_SUCCESS) {
        my_bluetooth_stop(); say(receiving?"File saved to SD /btshare":"File sent and verified by receiver");
        if(show_files&&mybt_sd_mounted()) render_files();
    } else if(m==M_IDLE && last_ui_mode==M_SCAN) {
        shown_revision=UINT32_MAX;
        if(!notice[0]) say("Scan finished. Select a MyBT device.");
    }
    int64_t now=esp_timer_get_time();
    if(now>=next_ui_update || m!=last_ui_mode) {
        next_ui_update=now+250000;
        if(!show_files) render_peers();
        update_status(); last_ui_mode=atomic_load(&mode);
    }
}
static void deleted(lv_event_t *e) {
    if(lv_event_get_target(e)!=app) return;
    if(timer) { lv_timer_delete(timer); timer=NULL; }
    my_bluetooth_stop();
    app=status_label=selection_label=list=pin_dialog=pin_entry=pin_keyboard=send_button=prev_button=next_button=NULL;
    go_back=NULL;
}
void my_bluetooth_create(lv_obj_t *parent,void (*back)(void)) {
    if(app && lv_obj_is_valid(app)) return;
    my_bluetooth_stop(); go_back=back; show_files=false; file_page=0; more_files=false;
    peer_selected=false; selected_file[0]=selected_name[0]=notice[0]=0;
    portENTER_CRITICAL(&peer_lock); peer_count=0; memset(peers,0,sizeof(peers)); peer_revision++; portEXIT_CRITICAL(&peer_lock);
    shown_revision=UINT32_MAX; last_ui_mode=-1; next_ui_update=0;
    app=panel(parent,0,0,240,320,BG);
    lv_obj_add_event_cb(app,deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *head=panel(app,0,0,240,36,0x0B1220);
    button(head,LV_SYMBOL_LEFT,4,4,40,28,back_cb,NULL);
    lv_obj_t *title=label(head,"MyBT",54,10,140,WHITE);
    lv_obj_set_style_text_font(title,&lv_font_montserrat_14,0);
    label(head,"BLE",201,11,34,GRAY);
    status_label=label(app,"",7,40,226,0x86EFAC);
    lv_obj_set_height(status_label,34);
    lv_label_set_long_mode(status_label,LV_LABEL_LONG_CLIP);
    button(app,"Scan devices",6,76,111,34,scan_cb,NULL);
    button(app,"Receive file",123,76,111,34,receive_cb,NULL);
    button(app,"Files /btshare",6,114,111,34,files_cb,NULL);
    button(app,"Stop",123,114,111,34,stop_cb,NULL);
    selection_label=label(app,"",7,152,226,GRAY);
    lv_label_set_long_mode(selection_label,LV_LABEL_LONG_CLIP);
    lv_obj_set_height(selection_label,34);
    list=panel(app,6,188,228,86,0x0B1220);
    lv_obj_add_flag(list,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list,LV_DIR_VER); lv_obj_set_scrollbar_mode(list,LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_all(list,4,0); lv_obj_set_style_pad_row(list,4,0);
    prev_button=button(app,LV_SYMBOL_LEFT,6,280,44,34,prev_cb,NULL);
    next_button=button(app,LV_SYMBOL_RIGHT,55,280,44,34,next_cb,NULL);
    send_button=button(app,"Send selected",104,280,130,34,send_cb,NULL);
    render_peers(); update_status();
    timer=lv_timer_create(tick,20,NULL);
}
