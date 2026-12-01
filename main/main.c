#include "backlight.h"
#include "bt_manager.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_xpt2046.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lock_screen.h"
#include "lvgl.h"
#include "messenger.hpp"
#include "my_files.hpp"
#include "net_manager.h"
#include "notification_controls.h"
#include "notification_menu.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "screens.h"
#include "touch_settings.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "esp_err.h"
#include "esp_partition.h"
#include "esp_spiffs.h"

static const char *TAG = "C5_MESSENGER_MAIN";
#define LCD_SPI_HOST SPI2_HOST
#define PIN_SPI_SCLK 6
#define PIN_SPI_MOSI 7
#define PIN_SPI_MISO 2
#define PIN_LCD_CS 23
#define PIN_LCD_DC 24
#define PIN_LCD_BL 25
#define PIN_TOUCH_CS 1
#define PIN_SD_CS 10
#define LCD_H_RES 240
#define LCD_V_RES 320

static esp_lcd_panel_io_handle_t lcd_io, touch_io;
static esp_lcd_panel_handle_t lcd_panel;
static esp_lcd_touch_handle_t touch_handle;
static lv_display_t *lvgl_display;
static lv_indev_read_cb_t original_touch_read;
/* Accessed only at startup or under the LVGL lock. */
static int offset_x, offset_y;
static int scale_x = TOUCH_SCALE_DEFAULT, scale_y = TOUCH_SCALE_DEFAULT;
static lv_point_t last_touch;

int touch_settings_get_x(void) { return offset_x; }
int touch_settings_get_y(void) { return offset_y; }

int touch_settings_get_scale_x(void) { return scale_x; }
int touch_settings_get_scale_y(void) { return scale_y; }

static void touch_scale_load(void) {
  nvs_handle_t nvs;
  uint16_t packed;
  esp_err_t err = nvs_open("c5_settings", NVS_READONLY, &nvs);
  if (err == ESP_OK) {
    err = nvs_get_u16(nvs, "touch_scale", &packed);
    nvs_close(nvs);
  }
  if (err == ESP_OK) {
    int x = packed & 0xff, y = packed >> 8;
    if (x >= TOUCH_SCALE_MIN && x <= TOUCH_SCALE_MAX && y >= TOUCH_SCALE_MIN &&
        y <= TOUCH_SCALE_MAX) {
      scale_x = x;
      scale_y = y;
    }
  } else if (err != ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGW(TAG, "Touch scale load: %s", esp_err_to_name(err));
  }
  ESP_LOGI(TAG, "Touch scale: X=%d%% Y=%d%%", scale_x, scale_y);
}

esp_err_t touch_settings_set_scale(int x, int y) {
  if (x < TOUCH_SCALE_MIN || x > TOUCH_SCALE_MAX || y < TOUCH_SCALE_MIN ||
      y > TOUCH_SCALE_MAX)
    return ESP_ERR_INVALID_ARG;
  if (x == scale_x && y == scale_y)
    return ESP_OK;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u16(nvs, "touch_scale", (uint16_t)((y << 8) | x));
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  if (err == ESP_OK) {
    scale_x = x;
    scale_y = y;
    ESP_LOGI(TAG, "Touch scale: X=%d%% Y=%d%%", x, y);
  }
  return err;
}

static void touch_settings_load(void) {
  nvs_handle_t nvs;
  uint8_t packed = 0;
  esp_err_t err = nvs_open("c5_settings", NVS_READONLY, &nvs);
  if (err == ESP_OK) {
    err = nvs_get_u8(nvs, "touch_xy", &packed);
    nvs_close(nvs);
  }
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
    ESP_LOGW(TAG, "Touch load: %s", esp_err_to_name(err));
  if (err == ESP_OK) {
    int x = packed & 0x0f, y = packed >> 4;
    /* Signed four-bit values; old positive settings remain compatible. */
    if (x >= 8)
      x -= 16;
    if (y >= 8)
      y -= 16;
    if (x >= TOUCH_OFFSET_MIN && x <= TOUCH_OFFSET_MAX &&
        y >= TOUCH_OFFSET_MIN && y <= TOUCH_OFFSET_MAX) {
      offset_x = x;
      offset_y = y;
    }
  }
  ESP_LOGI(TAG, "Touch offsets: X=%d right, Y=%d up", offset_x, offset_y);
}

esp_err_t touch_settings_set(int x, int y) {
  if (x < TOUCH_OFFSET_MIN || x > TOUCH_OFFSET_MAX || y < TOUCH_OFFSET_MIN ||
      y > TOUCH_OFFSET_MAX)
    return ESP_ERR_INVALID_ARG;
  if (x == offset_x && y == offset_y)
    return ESP_OK;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  uint8_t packed =
      (uint8_t)((((uint8_t)y & 0x0fu) << 4) | ((uint8_t)x & 0x0fu));
  err = nvs_set_u8(nvs, "touch_xy", packed);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  if (err == ESP_OK) {
    offset_x = x;
    offset_y = y;
    ESP_LOGI(TAG, "Touch offsets: X=%d right, Y=%d up", x, y);
  }
  return err;
}

static int clamp_coordinate(int value, int limit) {
  if (value < 0)
    return 0;
  if (value >= limit)
    return limit - 1;
  return value;
}

/* Scale around the exact screen midpoint, rounding to the nearest pixel.
 * Integer arithmetic avoids floating point in the touch read callback. */
static int scale_coordinate(int value, int limit, int percent) {
  int32_t numerator = (limit - 1) * 100 + (2 * value - (limit - 1)) * percent;
  return numerator >= 0 ? (numerator + 100) / 200 : (numerator - 100) / 200;
}

/* Apply correction AFTER XPT2046 mirroring and port scaling. */
static void touch_read_corrected(lv_indev_t *indev, lv_indev_data_t *data) {
  original_touch_read(indev, data);
  if (data->state == LV_INDEV_STATE_PRESSED) {
    int x = scale_coordinate(data->point.x, LCD_H_RES, scale_x);
    int y = scale_coordinate(data->point.y, LCD_V_RES, scale_y);
    last_touch.x = clamp_coordinate(x + offset_x, LCD_H_RES);
    last_touch.y = clamp_coordinate(y - offset_y, LCD_V_RES);
  }
  data->point = last_touch;
}

static void init_backlight(void) {
  gpio_config_t cfg = {
      .pin_bit_mask = 1ULL << PIN_LCD_BL,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_ERROR_CHECK(gpio_config(&cfg));
  ESP_ERROR_CHECK(backlight_init());
}

static void prepare_spi_cs(void) {
  const gpio_num_t pins[] = {PIN_LCD_CS, PIN_TOUCH_CS, PIN_SD_CS};

  for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
    ESP_ERROR_CHECK(gpio_reset_pin(pins[i]));
    ESP_ERROR_CHECK(gpio_set_level(pins[i], 1));
    ESP_ERROR_CHECK(gpio_set_direction(pins[i], GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_pullup_en(pins[i]));
  }
}

static void init_spi_bus(void) {
  spi_bus_config_t cfg = {
      .sclk_io_num = PIN_SPI_SCLK,
      .mosi_io_num = PIN_SPI_MOSI,
      .miso_io_num = PIN_SPI_MISO,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .max_transfer_sz = LCD_H_RES * 80 * sizeof(uint16_t),
  };
  prepare_spi_cs();
  ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &cfg, SPI_DMA_CH_AUTO));
  ESP_ERROR_CHECK(gpio_pullup_en(PIN_SPI_MISO));
  ESP_ERROR_CHECK(gpio_pullup_en(PIN_SPI_MOSI));

  vTaskDelay(pdMS_TO_TICKS(250));

  ESP_LOGI(TAG, "SPI idle MISO=%d (expected high with pull-up)",
           gpio_get_level(PIN_SPI_MISO));
  esp_log_level_set("sdmmc_cmd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_init", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_sd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdspi_host", ESP_LOG_VERBOSE);
  esp_log_level_set("sdspi_transaction", ESP_LOG_VERBOSE);

  esp_log_level_set("sdmmc_cmd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_init", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_sd", ESP_LOG_VERBOSE);
  esp_log_level_set("sdmmc_common", ESP_LOG_VERBOSE);
  esp_log_level_set("sdspi_host", ESP_LOG_VERBOSE);
  esp_log_level_set("sdspi_transaction", ESP_LOG_VERBOSE);
  esp_log_level_set("vfs_fat_sdmmc", ESP_LOG_VERBOSE);

  esp_err_t sd_err = my_files_mount();

  if (sd_err == ESP_OK) {
    ESP_LOGI(TAG, "SD card mounted during boot");
  } else {
    ESP_LOGW(TAG, "SD boot mount failed: %s (0x%x)", esp_err_to_name(sd_err),
             (unsigned int)sd_err);
  }
}

static void init_lcd(void) {
  esp_lcd_panel_io_spi_config_t cfg = {
      .dc_gpio_num = PIN_LCD_DC,
      .cs_gpio_num = PIN_LCD_CS,
      .pclk_hz = 40 * 1000 * 1000,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
      .spi_mode = 0,
      .trans_queue_depth = 10,
  };
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
      (esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &cfg, &lcd_io));
  esp_lcd_panel_dev_config_t panel_cfg = {
      .reset_gpio_num = -1,
      .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
      .bits_per_pixel = 16,
  };
  ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(lcd_io, &panel_cfg, &lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd_panel, true));
}

esp_err_t lock_screen_panel_power(bool on) {
  return esp_lcd_panel_disp_on_off(lcd_panel, on);
}

static void init_touch(void) {
  esp_lcd_panel_io_spi_config_t io_cfg =
      ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG(PIN_TOUCH_CS);
  io_cfg.pclk_hz = 2 * 1000 * 1000;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
      (esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &touch_io));
  esp_lcd_touch_config_t cfg = {
      .x_max = LCD_H_RES,
      .y_max = LCD_V_RES,
      .rst_gpio_num = -1,
      .int_gpio_num = -1,
      .levels = {.reset = 0, .interrupt = 0},
      .flags = {.swap_xy = false, .mirror_x = true, .mirror_y = false},
  };
  ESP_ERROR_CHECK(esp_lcd_touch_new_spi_xpt2046(touch_io, &cfg, &touch_handle));
}

static void init_lvgl(void) {
  const lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
  ESP_ERROR_CHECK(lvgl_port_init(&cfg));
  const lvgl_port_display_cfg_t disp_cfg = {
      .io_handle = lcd_io,
      .panel_handle = lcd_panel,
      .control_handle = NULL,
      .buffer_size = LCD_H_RES * 20,
      .double_buffer = false,
      .hres = LCD_H_RES,
      .vres = LCD_V_RES,
      .monochrome = false,
      .color_format = LV_COLOR_FORMAT_RGB565,
      .rotation = {.swap_xy = false, .mirror_x = false, .mirror_y = false},
      .flags = {.buff_dma = true,
                .buff_spiram = false,
                .sw_rotate = false,
                .swap_bytes = true,
                .full_refresh = false,
                .direct_mode = false},
  };
  lvgl_display = lvgl_port_add_disp(&disp_cfg);
  if (!lvgl_display)
    abort();
  const lvgl_port_touch_cfg_t touch_cfg = {
      .disp = lvgl_display,
      .handle = touch_handle,
  };
  if (!lvgl_port_lock(0))
    abort();
  lv_indev_t *indev = lvgl_port_add_touch(&touch_cfg);
  if (!indev)
    abort();
  original_touch_read = lv_indev_get_read_cb(indev);
  if (!original_touch_read)
    abort();
  lv_indev_set_read_cb(indev, touch_read_corrected);
  lvgl_port_unlock();
}

static esp_err_t init_spiffs(void) {
  if (esp_spiffs_mounted("storage"))
    return ESP_OK;

  const esp_partition_t *partition = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");

  if (!partition) {
    ESP_LOGE("SPIFFS", "Storage partition not found");
    return ESP_ERR_NOT_FOUND;
  }

  esp_vfs_spiffs_conf_t conf = {.base_path = "/spiffs",
                                .partition_label = "storage",
                                .max_files = 3,
                                .format_if_mount_failed = true};

  esp_err_t err = esp_vfs_spiffs_register(&conf);

  if (err != ESP_OK) {
    ESP_LOGE("SPIFFS", "Mount failed: %s", esp_err_to_name(err));
    return err;
  }

  size_t total = 0;
  size_t used = 0;

  err = esp_spiffs_info("storage", &total, &used);

  if (err == ESP_OK) {
    ESP_LOGI("SPIFFS", "Mounted: total=%u used=%u free=%u", (unsigned)total,
             (unsigned)used, (unsigned)(total - used));
  }

  return ESP_OK;
}

void app_main(void) {
  ESP_LOGI(TAG, "Starting ESP32-C5 system");

  esp_err_t err = nvs_flash_init();

  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }

  ESP_ERROR_CHECK(err);

  touch_settings_load();
  touch_scale_load();

  init_backlight();
  init_spi_bus();
  init_lcd();
  init_touch();
  init_lvgl();

  esp_err_t spiffs_err = init_spiffs();

  notification_menu_init();
  notification_controls_init();
  notification_menu_capture_logs();

  if (spiffs_err == ESP_OK) {
    notification_menu_post("System", "C5 is ready");
  } else {
    ESP_LOGE(TAG, "Notification storage unavailable");
  }

  esp_err_t bt_err = bt_manager_init();

  if (bt_err != ESP_OK) {
    ESP_LOGE(TAG, "Bluetooth init: %s", esp_err_to_name(bt_err));
  }

  notification_menu_init();
  notification_controls_init();
  notification_menu_capture_logs();

  notification_menu_init();
  notification_controls_init();
  notification_menu_capture_logs();

  notification_menu_post("System", "Carson C5 boot successful");

  net_manager_init();

  if (lvgl_port_lock(0)) {
    screens_init();
    lvgl_port_unlock();
  }

  ESP_LOGI(TAG, "System ready");
  ESP_LOGI(TAG, "Free heap: %lu bytes",
           (unsigned long)esp_get_free_heap_size());

  while (true) {
    if (lvgl_port_lock(pdMS_TO_TICKS(100))) {
      screens_tick();
      lvgl_port_unlock();
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}