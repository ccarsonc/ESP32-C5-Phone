#include "my_files.hpp"
#include "driver/sdspi_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "my_files_config.hpp"
#include "sdmmc_cmd.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static esp_err_t my_files_mount_internal(bool allow_format);

namespace {
constexpr int W = 240, H = 320;
constexpr size_t MAX_PATH = 512, MAX_ENTRIES = 256;
constexpr uint32_t BLACK = 0x000000, BLUE = 0x2196F3, WHITE = 0xFFFFFF,
                   GRAY = 0xAAAAAA;
sdmmc_card_t *card = nullptr;
lv_obj_t *base = nullptr, *list = nullptr, *feedback = nullptr;
void (*go_back)(void) = nullptr;
std::string path = MY_FILES_SD_ROOT, selected;
bool selected_dir = false;
struct Entry {
  std::string name;
  bool directory;
  uint64_t size;
};
std::vector<Entry> entries;
void show_main(const char *message = nullptr);
void show_browser();
void say(const char *s) {
  if (feedback)
    lv_label_set_text(feedback, s);
}
lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h, uint32_t color) {
  auto *o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}
lv_obj_t *label(lv_obj_t *p, const char *s, int x, int y, int w,
                uint32_t color = WHITE) {
  auto *o = lv_label_create(p);
  lv_label_set_text(o, s);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_width(o, w);
  lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_text_font(o, &lv_font_montserrat_14, 0);
  lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
  return o;
}
lv_obj_t *button(lv_obj_t *p, const char *s, int x, int y, int w, int h,
                 lv_event_cb_t cb, void *data = nullptr) {
  auto *o = lv_button_create(p);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(BLUE), 0);
  lv_obj_set_style_radius(o, 6, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  auto *l = label(o, s, 0, 0, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(l);
  lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, data);
  return o;
}
void reset() {
  lv_obj_clean(base);
  list = feedback = nullptr;
  entries.clear();
  selected.clear();
  selected_dir = false;
}
void exit_cb(lv_event_t *) {
  if (go_back)
    go_back();
}
void main_cb(lv_event_t *) { show_main(); }
void browse_cb(lv_event_t *) {
  if (card) {
    path = MY_FILES_SD_ROOT;
    show_browser();
  }
}

void mount_format_cancel_cb(lv_event_t *) { show_main("Format cancelled"); }

void mount_format_execute(void *) {
  ESP_LOGW("MY_FILES", "User approved SD card formatting");

  esp_err_t err = my_files_mount_internal(true);

  if (err == ESP_OK) {
    show_main("SD card ready");
  } else {
    char msg[100];

    snprintf(msg, sizeof(msg), "Format/mount failed: %s", esp_err_to_name(err));

    show_main(msg);
  }
}

void mount_format_confirm_cb(lv_event_t *e) {
  auto *btn = (lv_obj_t *)lv_event_get_target(e);

  lv_obj_add_state(btn, LV_STATE_DISABLED);

  show_main("Preparing SD card...");

  lv_async_call(mount_format_execute, nullptr);
}

void show_mount_format_dialog() {
  auto *overlay = panel(base, 0, 0, W, H, BLACK);

  lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
  lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);

  auto *dialog = panel(overlay, 8, 65, 224, 190, 0x202020);

  lv_obj_set_style_radius(dialog, 10, 0);

  label(dialog, "Unsupported filesystem?", 10, 12, 204);

  auto *description = label(dialog,
                            "The SD card filesystem could not be mounted. "
                            "Format the card as FAT?",
                            10, 40, 204);

  lv_label_set_long_mode(description, LV_LABEL_LONG_WRAP);

  auto *warning = label(dialog, "WARNING: All data will be erased.", 10, 105,
                        204, 0xFF5555);

  lv_label_set_long_mode(warning, LV_LABEL_LONG_WRAP);

  button(dialog, "Cancel", 10, 144, 97, 36, mount_format_cancel_cb);

  auto *format =
      button(dialog, "Format", 117, 144, 97, 36, mount_format_confirm_cb);

  lv_obj_set_style_bg_color(format, lv_color_hex(0xB91C1C), 0);
}

void toggle_cb(lv_event_t *) {
  if (card) {
    esp_err_t err = my_files_unmount();

    show_main(err == ESP_OK ? "SD card unmounted" : esp_err_to_name(err));

    return;
  }

  esp_err_t err = my_files_mount();

  switch (err) {
  case ESP_OK:
    show_main("SD card mounted");
    break;

  case ESP_FAIL:
    show_main("Filesystem mount failed");
    // Do not offer formatting automatically during hardware diagnosis.
    break;

  case ESP_ERR_NOT_SUPPORTED:
    show_main("SD card initialization failed");
    break;

  case ESP_ERR_TIMEOUT:
    show_main("SD timeout: check SPI, CS and power.");
    break;

  case ESP_ERR_INVALID_ARG:
    show_main("Invalid SD configuration");
    break;

  default:
    show_main(esp_err_to_name(err));
    break;
  }
}

void header(const char *title, lv_event_cb_t back) {
  panel(base, 0, 0, W, 40, 0x151515);
  button(base, LV_SYMBOL_LEFT, 4, 5, 38, 30, back);
  label(base, title, 48, 11, 188);
}

void format_cancel_cb(lv_event_t *e) {
  auto *overlay = static_cast<lv_obj_t *>(lv_event_get_user_data(e));

  if (overlay && lv_obj_is_valid(overlay))
    lv_obj_delete(overlay);
}

void format_confirm_cb(lv_event_t *) {
  if (!card) {
    show_main("Mount SD card first");
    return;
  }

  ESP_LOGW("MY_FILES", "Formatting SD card...");

  esp_err_t err = esp_vfs_fat_sdcard_format(MY_FILES_SD_ROOT, card);

  ESP_LOGI("MY_FILES", "Format result: %s", esp_err_to_name(err));

  path = MY_FILES_SD_ROOT;
  selected.clear();
  selected_dir = false;

  if (err == ESP_OK) {
    show_main("SD card formatted successfully");
  } else {
    char msg[100];

    snprintf(msg, sizeof(msg), "Format failed: %s", esp_err_to_name(err));

    show_main(msg);
  }
}

void format_cb(lv_event_t *) {
  if (!card) {
    say("Mount SD card first");
    return;
  }

  auto *overlay = panel(base, 0, 0, W, H, BLACK);

  lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
  lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);

  auto *dialog = panel(overlay, 10, 75, 220, 170, 0x202020);

  lv_obj_set_style_radius(dialog, 10, 0);

  label(dialog, "Format SD Card?", 10, 12, 200);

  auto *warning = label(dialog,
                        "All files and folders will be deleted. "
                        "This cannot be undone.",
                        10, 43, 200, 0xFF7777);

  lv_label_set_long_mode(warning, LV_LABEL_LONG_WRAP);

  button(dialog, "Cancel", 10, 120, 95, 36, format_cancel_cb, overlay);

  auto *confirm = button(dialog, "Format", 115, 120, 95, 36, format_confirm_cb);

  lv_obj_set_style_bg_color(confirm, lv_color_hex(0xB91C1C), 0);
}

void show_main(const char *message) {
  reset();

  header("MyFiles", exit_cb);

  label(base, "SD Card", 12, 50, 216);

  label(base, card ? "Mounted" : "Not mounted", 12, 73, 216,
        card ? 0x00FF04 : GRAY);

  if (card) {
    char info[64];

    unsigned long long mb =
        (uint64_t)card->csd.capacity * card->csd.sector_size / 1048576ULL;

    snprintf(info, sizeof(info), "Capacity: %llu MiB", mb);

    label(base, info, 12, 96, 216);
  }

  // Mount / Unmount
  button(base, card ? "Unmount" : "Mount", 10, 126, 220, 42, toggle_cb);

  // Browse
  auto *browse = button(base, "Browse", 10, 176, 220, 42, browse_cb);

  // Format
  auto *format = button(base, "Format SD Card", 10, 226, 220, 42, format_cb);

  lv_obj_set_style_bg_color(format, lv_color_hex(0xB91C1C), 0);

  // Disable unavailable operations
  if (!card) {
    lv_obj_add_state(browse, LV_STATE_DISABLED);
    lv_obj_add_state(format, LV_STATE_DISABLED);
  }

  // Feedback
  feedback =
      label(base,
            message ? message
                    : (MY_FILES_SD_CS < 0 ? "Configure SD CS GPIO first" : ""),
            10, 278, 220, GRAY);

  lv_label_set_long_mode(feedback, LV_LABEL_LONG_WRAP);
}

void up_cb(lv_event_t *) {
  if (path == MY_FILES_SD_ROOT)
    return;
  auto pos = path.find_last_of('/');
  if (pos != std::string::npos)
    path.resize(pos);
  show_browser();
}
void home_cb(lv_event_t *) {
  path = MY_FILES_SD_ROOT;
  show_browser();
}
void down_cb(lv_event_t *) {
  if (!selected_dir || selected.empty()) {
    say("Select a folder first");
    return;
  }
  std::string next = path + "/" + selected;
  if (next.size() >= MAX_PATH) {
    say("Path too long");
    return;
  }
  path = next;
  show_browser();
}
void select_cb(lv_event_t *e) {
  size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);
  if (i >= entries.size())
    return;
  const auto &entry = entries[i];
  selected = entry.name;
  selected_dir = entry.directory;
  for (uint32_t j = 0; j < lv_obj_get_child_count(list); ++j) {
    auto *row = lv_obj_get_child(list, j);
    if (j == i)
      lv_obj_add_state(row, LV_STATE_CHECKED);
    else
      lv_obj_remove_state(row, LV_STATE_CHECKED);
  }
  char msg[100];
  if (entry.directory)
    snprintf(msg, sizeof(msg), "Folder: %s", entry.name.c_str());
  else
    snprintf(msg, sizeof(msg), "%llu bytes | %s",
             (unsigned long long)entry.size, entry.name.c_str());
  say(msg);
}
void show_browser() {
  reset();
  if (!card) {
    show_main("Mount SD card first");
    return;
  }
  header(path.c_str(), main_cb);
  button(base, "Up", 4, 44, 74, 32, up_cb);
  button(base, "Down", 83, 44, 74, 32, down_cb);
  button(base, "Home", 162, 44, 74, 32, home_cb);
  list = panel(base, 0, 82, W, 210, 0x101010);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(list, 4, 0);
  lv_obj_set_style_pad_row(list, 3, 0);
  feedback = label(base, "Select a folder, then Down", 5, 298, 230, GRAY);
  DIR *dir = opendir(path.c_str());
  if (!dir) {
    char m[80];
    snprintf(m, sizeof(m), "Open failed: %s", strerror(errno));
    say(m);
    return;
  }
  bool capped = false;
  int read_error = 0;
  for (;;) {
    errno = 0;
    dirent *de = readdir(dir);
    if (!de) {
      read_error = errno;
      break;
    }
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
      continue;
    if (entries.size() >= MAX_ENTRIES) {
      capped = true;
      break;
    }
    std::string full = path + "/" + de->d_name;
    if (full.size() >= MAX_PATH)
      continue;
    struct stat st{};
    if (stat(full.c_str(), &st) != 0)
      continue;
    entries.push_back({de->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size});
  }
  closedir(dir);
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.directory != b.directory)
      return a.directory > b.directory;
    return a.name < b.name;
  });
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto &entry = entries[i];
    std::string title =
        (entry.directory ? LV_SYMBOL_DIRECTORY "  " : LV_SYMBOL_FILE "  ") +
        entry.name;
    auto *row = button(list, title.c_str(), 0, 0, 232, 34, select_cb,
                       (void *)(uintptr_t)i);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x292929), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(BLUE), LV_STATE_CHECKED);
    auto *l = lv_obj_get_child(row, 0);
    lv_obj_set_width(l, 218);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
  }
  if (read_error)
    say("Directory read error");
  else if (capped)
    say("Showing first 256 entries");
  else if (entries.empty())
    say("Empty directory");
}
} // namespace

static esp_err_t my_files_mount_internal(bool allow_format) {
  if (card)
    return ESP_OK;

  ESP_LOGI("MY_FILES", "Initializing SD card, format allowed: %s",
           allow_format ? "yes" : "no");

  if (MY_FILES_SD_HOST != SPI2_HOST || MY_FILES_SD_CS != 10) {
    ESP_LOGE("MY_FILES", "Expected SPI2_HOST and SD CS GPIO10");
    return ESP_ERR_INVALID_ARG;
  }
  esp_log_level_set("sdmmc_cmd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_init", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_sd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdspi_host", ESP_LOG_VERBOSE);
  ESP_LOGI("MY_FILES", "SPI2: SCK=6 MOSI=7 MISO=2 CS=10, 400 kHz");
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();

  host.slot = MY_FILES_SD_HOST;
  host.max_freq_khz = 400; // Diagnostic speed; raise after reliable mounting.

  sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();

  dev.host_id = MY_FILES_SD_HOST;
  dev.gpio_cs = (gpio_num_t)MY_FILES_SD_CS;
  dev.gpio_cd = GPIO_NUM_NC;
  dev.gpio_wp = GPIO_NUM_NC;
  dev.gpio_int = GPIO_NUM_NC;

  esp_vfs_fat_sdmmc_mount_config_t cfg{};

  cfg.format_if_mount_failed = allow_format;
  cfg.max_files = 5;
  cfg.allocation_unit_size = 0;

  vTaskDelay(pdMS_TO_TICKS(100));

  sdmmc_card_t *mounted = nullptr;

  esp_err_t err =
      esp_vfs_fat_sdspi_mount(MY_FILES_SD_ROOT, &host, &dev, &cfg, &mounted);

  if (err != ESP_OK) {
    ESP_LOGE("MY_FILES", "SD mount failed: %s (0x%x)", esp_err_to_name(err),
             err);

    if (err == ESP_FAIL) {
      ESP_LOGW("MY_FILES", "Unable to mount FAT filesystem");
    }

    return err;
  }

  card = mounted;
  path = MY_FILES_SD_ROOT;

  sdmmc_card_print_info(stdout, card);

  ESP_LOGI("MY_FILES", "SD card mounted");

  return ESP_OK;
}

esp_err_t my_files_mount(void) { return my_files_mount_internal(false); }

esp_err_t my_files_unmount(void) {
  if (!card)
    return ESP_OK;
  esp_err_t err = esp_vfs_fat_sdcard_unmount(MY_FILES_SD_ROOT, card);
  if (err == ESP_OK) {
    card = nullptr;
    path = MY_FILES_SD_ROOT;
  }
  ESP_LOGI("MY_FILES", "Unmount: %s", esp_err_to_name(err));
  return err;
}
bool my_files_is_mounted(void) { return card != nullptr; }
void my_files_create(lv_obj_t *parent, void (*back)(void)) {
  go_back = back;
  base = panel(parent, 0, 0, W, H, BLACK);
  path = MY_FILES_SD_ROOT;
  show_main();
}

extern "C" esp_err_t my_files_boot_mount(void) { return my_files_mount(); }