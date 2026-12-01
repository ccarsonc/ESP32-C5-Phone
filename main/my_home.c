#include "my_home.h"
#include "calculator.hpp"
#include "device_clock.h"
#include "mjpeg_player.hpp"
#include "my_files.hpp"
#include "mycalendar.h"

static uint32_t home_tab_index;

/* Remember the active launcher page. */
static void home_tab_changed(lv_event_t *e) {
  lv_obj_t *tv = lv_event_get_current_target(e);
  home_tab_index = lv_tabview_get_tab_active(tv);
}

static void open_my_bluetooth(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_MY_BT);
}

/* MyFiles */
static void files_back(void) { c5_ui_render(P_HOME); }

static void open_files(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_FILES);
}

/* Settings */
static void open_settings(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_SETTINGS);
}

/* MyFilm */
static void open_myfilm(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_MJPEG);
}

/* Launcher tile */
static void launcher_tile(lv_obj_t *parent, const char *caption, int col,
                          int row, lv_event_cb_t cb) {
  lv_obj_t *tile = c5_ui_button(parent, caption, 5 + col * 79, 12 + row * 79,
                                72, 62, 0x2196F3, cb, NULL);

  lv_obj_t *label = lv_obj_get_child(tile, 0);

  lv_obj_set_style_text_font(label, &lv_font_montserrat_12, 0);

  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);

  if (!cb)
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_CLICKABLE);
}

/* Calendar */
static void calendar_back(void) { c5_ui_render(P_HOME); }

static void open_calendar(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_CALENDAR);
}

/* Calculator */
static void calculator_back(void) { c5_ui_render(P_HOME); }

static void open_calculator(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    return;

  calculator_open(calculator_back);
}

/* YellowBox home screen */
void my_home_create(void) {
  lv_obj_set_style_bg_color(c5_ui_root, lv_color_hex(0x000000), 0);

  /* Top status bar */
  lv_obj_t *status = c5_ui_panel(c5_ui_root, 0, 0, W, 24, 0x000000);

  device_clock_header(status, 5);

  lv_obj_t *c5 = c5_ui_text(status, "C5", 108, 5, 0xFFFFFF, 24);

  lv_obj_set_style_text_font(c5, &lv_font_montserrat_12, 0);

  lv_obj_set_style_text_align(c5, LV_TEXT_ALIGN_CENTER, 0);

  /* Horizontal launcher pages */
  lv_obj_t *tv = lv_tabview_create(c5_ui_root);

  lv_obj_set_pos(tv, 0, 24);
  lv_obj_set_size(tv, W, H - 24);

  lv_obj_set_style_bg_color(tv, lv_color_hex(0x000000), 0);

  lv_obj_set_style_bg_opa(tv, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(tv, 0, 0);
  lv_obj_set_style_border_width(tv, 0, 0);

  lv_tabview_set_tab_bar_position(tv, LV_DIR_BOTTOM);
  lv_tabview_set_tab_bar_size(tv, 32);

  lv_obj_t *content = lv_tabview_get_content(tv);

  lv_obj_set_scroll_dir(content, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(content, LV_SCROLL_SNAP_START);
  lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_pad_all(content, 0, 0);
  lv_obj_set_style_pad_column(content, 0, 0);

  /* Create five launcher pages */
  lv_obj_t *tabs[5];

  for (int i = 0; i < 5; ++i) {
    tabs[i] = lv_tabview_add_tab(tv, "\xE2\x80\xA2");

    lv_obj_set_style_bg_color(tabs[i], lv_color_hex(0x000000), 0);

    lv_obj_set_style_bg_opa(tabs[i], LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(tabs[i], 0, 0);

    lv_obj_set_scrollbar_mode(tabs[i], LV_SCROLLBAR_MODE_OFF);

    lv_obj_set_scrollable(tabs[i], false);
  }

  /* Bottom page indicator */
  lv_obj_t *bar = lv_tabview_get_tab_bar(tv);

  lv_obj_set_style_bg_color(bar, lv_color_hex(0x000000), 0);

  lv_obj_set_style_pad_all(bar, 0, 0);
  lv_obj_set_style_pad_column(bar, 0, 0);

  for (uint32_t i = 0; i < lv_obj_get_child_count(bar); ++i) {

    lv_obj_t *dot = lv_obj_get_child(bar, i);

    lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);

    lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, LV_STATE_CHECKED);

    lv_obj_set_style_border_width(dot, 0, 0);

    lv_obj_set_style_border_width(dot, 0, LV_STATE_CHECKED);

    lv_obj_set_style_text_color(dot, lv_color_hex(0x666666), 0);

    lv_obj_set_style_text_color(dot, lv_color_hex(0x00FF04), LV_STATE_CHECKED);

    lv_obj_set_style_text_font(dot, &lv_font_montserrat_14, 0);
  }

  /* Page 1 */
  launcher_tile(tabs[0], "MyFiles", 0, 0, open_files);

  launcher_tile(tabs[0], "MyCamera", 1, 0, NULL);

  launcher_tile(tabs[0], "MyQR\nSuite", 2, 0, NULL);

  launcher_tile(tabs[0], "MyFilm", 0, 1, open_myfilm);

  launcher_tile(tabs[0], "MyMessage", 1, 1, c5_ui_to_chats);

  launcher_tile(tabs[0], "MyCall", 2, 1, NULL);

  launcher_tile(tabs[0], "Ruler", 0, 2, NULL);

  launcher_tile(tabs[0], "Calculator", 1, 2, open_calculator);

  launcher_tile(tabs[0], "Settings", 2, 2, open_settings);

  /* Page 2 */
  launcher_tile(tabs[1], "Rotate\nDisplay", 0, 2, NULL);

  launcher_tile(tabs[1], "MyCalendar", 1, 2, open_calendar);

  launcher_tile(tabs[2], "MyBT", 0, 0, open_my_bluetooth);

  /* Restore previously selected launcher page */
  lv_tabview_set_active(tv, home_tab_index < 5 ? home_tab_index : 0,
                        LV_ANIM_OFF);

  lv_obj_add_event_cb(tv, home_tab_changed, LV_EVENT_VALUE_CHANGED, NULL);
}

/* Application entry points */

void my_home_open_files(void) { my_files_create(c5_ui_root, files_back); }

void my_home_open_calendar(void) {
  mycalendar_create(c5_ui_root, calendar_back);
}