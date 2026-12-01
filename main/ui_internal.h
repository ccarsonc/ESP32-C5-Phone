#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>
#define W 240
#define H 320
#define STATUS_H 20
#define HEADER_H 43
#define BODY_TOP (STATUS_H + HEADER_H)
#define KEY_Y 190
#define KEY_H 130
#define COMPOSE_H 42
#define NAV_Y 281
#define DARK 0x101827
#define BLUE 0x2563EB
#define BG 0xF1F5F9
#define MUTED 0x64748B

typedef enum {
  P_HOME,
  P_FILES,
  P_CALENDAR,
  P_DATE_TIME,
  P_SETTINGS,
  P_RADIO,
  P_PROFILE,
  P_DISPLAY,
  P_TOUCH,
  P_TOUCH_CALIBRATION,
  P_STORAGE,
  P_SYSTEM,
  P_SENSORS,
  P_ABOUT,
  P_CHATS,
  P_CONTACTS,
  P_THREAD,
  P_EDIT,
  P_NEW,
  P_SEARCH,
  P_DEVICE,
  P_REQUEST,
  P_WIFI,
  P_MJPEG,
  P_BT,
  P_MY_BT,
  P_LOCK_SCREEN,
  P_LOCK_SCREEN_OFF
} page_t;
extern lv_obj_t *c5_ui_root;
extern bool c5_ui_radio_enabled;

void c5_ui_render(page_t next);
void c5_ui_to_new(lv_event_t *e);
void c5_ui_to_home(lv_event_t *e);
void c5_ui_to_settings(lv_event_t *e);
void c5_ui_to_chats(lv_event_t *e);
void c5_ui_settings_edit_profile(lv_event_t *e);
void screens_radio_disabled(void);
lv_obj_t *c5_ui_panel(lv_obj_t *, int, int, int, int, uint32_t);
lv_obj_t *c5_ui_text(lv_obj_t *, const char *, int, int, uint32_t, int);
lv_obj_t *c5_ui_button(lv_obj_t *, const char *, int, int, int, int, uint32_t,
                       lv_event_cb_t, void *);
void c5_ui_make_header(const char *, bool, lv_event_cb_t, bool);
lv_obj_t *c5_ui_make_scroller(int, int);
void ui_cancel_dialog(lv_event_t *e);
