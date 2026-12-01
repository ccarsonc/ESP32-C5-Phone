
#include "mjpeg_player.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "jpeg_decoder.h"
#include "misc/cache/instance/lv_image_cache.h"
#include "my_files.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <vector>

#if __has_include("lvgl/private/misc/cache/instance/lv_image_cache.h")
#include "lvgl/private/misc/cache/instance/lv_image_cache.h"
#elif __has_include("lvgl/misc/cache/instance/lv_image_cache.h")
#include "lvgl/misc/cache/instance/lv_image_cache.h"
#elif __has_include("lvgl/misc/cache/lv_image_cache.h")
#include "lvgl/misc/cache/lv_image_cache.h"
#endif

namespace {
constexpr char ROOT[] = "/sdcard/mjpeg";
constexpr int W = 240, H = 320, VH = 180;
constexpr size_t JPEG_CAP = 256 * 1024, PIX_CAP = 240 * 180 * 2;
constexpr unsigned FPS = 10;
static lv_obj_t *root = nullptr, *image = nullptr, *status = nullptr,
                *progress = nullptr, *play_label = nullptr;
static lv_timer_t *timer = nullptr;
static FILE *file = nullptr;
static uint8_t *jpeg = nullptr, *pixels = nullptr;
static lv_image_dsc_t frame{};
static std::vector<std::string> names;
static std::string current;
static void (*exit_app)(void) = nullptr;
static bool playing = false, ended = false, loop = false;
static long file_size = 0;
static unsigned frames = 0;
static void browser();
static void player(size_t i);
static lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h,
                       unsigned color) {
  auto *o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(o, false);
  return o;
}
static lv_obj_t *label(lv_obj_t *p, const char *s, int x, int y, int w) {
  auto *o = lv_label_create(p);
  lv_label_set_text(o, s);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_width(o, w);
  lv_obj_set_style_text_color(o, lv_color_hex(0xffffff), 0);
  lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
  return o;
}
static lv_obj_t *btn(lv_obj_t *p, const char *s, int x, int y, int w, int h,
                     lv_event_cb_t cb, void *data = nullptr) {
  auto *o = lv_button_create(p);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(0x26394f), 0);
  lv_obj_set_style_radius(o, 7, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  auto *l = label(o, s, 0, 0, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(l);
  lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, data);
  return o;
}
static void release_playback() {
  if (timer) {
    lv_timer_delete(timer);
    timer = nullptr;
  }
  if (image) {
    lv_image_set_src(image, nullptr);
    image = nullptr;
  }
  if (pixels)
    lv_image_cache_drop(&frame);
  if (file) {
    fclose(file);
    file = nullptr;
  }
  free(jpeg);
  jpeg = nullptr;
  free(pixels);
  pixels = nullptr;
  playing = false;
  ended = false;
  status = progress = play_label = nullptr;
}
static void root_deleted(lv_event_t *) {
  // Children are still present during LV_EVENT_DELETE on the parent.
  // Do not touch child widgets here; the whole tree is being removed.
  image = nullptr;
  release_playback();
  root = nullptr;
  names.clear();
}
static void clear() {
  release_playback();
  lv_obj_clean(root);
}
static void back_home(lv_event_t *) {
  auto cb = exit_app;
  mjpeg_player_close();
  if (cb)
    cb();
}
static void back_browser(lv_event_t *) { browser(); }
static void header(const char *s, lv_event_cb_t cb) {
  auto *bar = panel(root, 0, 0, W, 40, 0x111c2b);
  btn(bar, LV_SYMBOL_LEFT, 4, 4, 38, 32, cb);
  label(bar, s, 50, 10, 185);
}
static bool supported(const char *s) {
  const char *ext = strrchr(s, '.');
  return ext && (!strcasecmp(ext, ".mjpeg") || !strcasecmp(ext, ".mjpg"));
}
static void open_file(lv_event_t *e) {
  player((size_t)(uintptr_t)lv_event_get_user_data(e));
}
static void refresh(lv_event_t *) { browser(); }
static void browser() {
  clear();
  header("MJPEG Player", back_home);
  label(root, ROOT, 8, 48, 224);
  btn(root, "Refresh", 156, 70, 76, 30, refresh);
  names.clear();
  if (!my_files_is_mounted()) {
    label(root, "SD card not mounted", 8, 110, 224);
    return;
  }
  DIR *d = opendir(ROOT);
  if (!d) {
    label(root, "Create /sdcard/mjpeg", 8, 110, 224);
    return;
  }
  while (auto *e = readdir(d)) {
    if (!supported(e->d_name))
      continue;
    std::string p = std::string(ROOT) + "/" + e->d_name;
    struct stat st{};
    if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode))
      names.emplace_back(e->d_name);
    if (names.size() >= 128)
      break;
  }
  closedir(d);
  std::sort(names.begin(), names.end());
  auto *list = panel(root, 4, 106, 232, 210, 0x101721);
  lv_obj_set_scrollable(list, true);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(list, 4, 0);
  lv_obj_set_style_pad_row(list, 4, 0);
  if (names.empty())
    label(list, "No MJPEG files", 0, 0, 220);
  for (size_t i = 0; i < names.size(); ++i)
    btn(list, names[i].c_str(), 0, 0, 224, 42, open_file, (void *)(uintptr_t)i);
}
// Raw MJPEG: consecutive complete JPEGs. Scan SOI, then parse marker lengths
// so an embedded thumbnail or marker-like bytes in APP segments cannot end a
// frame.
static int next_frame(size_t &n) {
  n = 0;
  int c, prev = -1;
  size_t scan = 0;
  while ((c = fgetc(file)) != EOF) {
    if (++scan > JPEG_CAP)
      return -1;
    if (prev == 0xff && c == 0xd8)
      break;
    prev = c;
  }
  if (c == EOF)
    return ferror(file) ? -1 : 0;
  jpeg[n++] = 0xff;
  jpeg[n++] = 0xd8;
  auto get = [&]() -> int {
    if (n >= JPEG_CAP)
      return -1;
    int b = fgetc(file);
    if (b != EOF)
      jpeg[n++] = (uint8_t)b;
    return b;
  };
  bool entropy = false;
  for (;;) {
    int b = get();
    if (b < 0)
      return -1;
    if (b != 0xff) {
      if (entropy)
        continue;
      return -1;
    }
    do {
      b = get();
      if (b < 0)
        return -1;
    } while (b == 0xff);
    if (entropy && (b == 0 || (b >= 0xd0 && b <= 0xd7)))
      continue;
    if (b == 0xd9)
      return 1;
    if (b == 0xd8 || b == 0)
      return -1;
    if (b == 1 || (b >= 0xd0 && b <= 0xd7))
      continue;
    int hi = get(), lo = get();
    if (hi < 0 || lo < 0)
      return -1;
    int len = (hi << 8) | lo;
    if (len < 2)
      return -1;
    for (int k = 2; k < len; k++)
      if (get() < 0)
        return -1;
    entropy = (b == 0xda);
  }
}
static void state(const char *s) {
  if (status)
    lv_label_set_text(status, s);
}
static void set_play(bool on) {
  playing = on;
  if (play_label)
    lv_label_set_text(play_label, on ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}
static void restart() {
  if (!file)
    return;
  clearerr(file);
  if (fseek(file, 0, SEEK_SET) != 0) {
    state("Seek failed");
    set_play(false);
    return;
  }
  frames = 0;
  ended = false;
  lv_bar_set_value(progress, 0, LV_ANIM_OFF);
  set_play(true);
  state("Playing");
}
static void play_cb(lv_event_t *) {
  if (!file)
    return;
  if (ended) {
    restart();
    return;
  }
  set_play(!playing);
  state(playing ? "Playing" : "Paused");
}
static void restart_cb(lv_event_t *) { restart(); }
static void stop_cb(lv_event_t *) {
  if (!file)
    return;
  set_play(false);
  ended = true;
  state("Stopped");
}
static void loop_cb(lv_event_t *e) {
  loop = !loop;
  auto *o = (lv_obj_t *)lv_event_get_target(e);
  lv_obj_set_style_bg_color(o, lv_color_hex(loop ? 0x22794c : 0x26394f), 0);
}
static void tick(lv_timer_t *) {
  if (!playing || !file)
    return;
  size_t n = 0;
  int result = next_frame(n);
  if (result == 0) {
    if (loop && frames) {
      restart();
      return;
    }
    ended = true;
    set_play(false);
    state("Finished");
    return;
  }
  if (result < 0) {
    ended = true;
    set_play(false);
    state("Invalid / oversized JPEG");
    return;
  }
  esp_jpeg_image_cfg_t cfg{};
  cfg.indata = jpeg;
  cfg.indata_size = n;
  cfg.outbuf = pixels;
  cfg.outbuf_size = PIX_CAP;
  cfg.out_format = JPEG_IMAGE_FORMAT_RGB565;
  cfg.out_scale = JPEG_IMAGE_SCALE_0;
  cfg.flags.swap_color_bytes = 0;
  esp_jpeg_image_output_t out{};
  esp_err_t err = esp_jpeg_decode(&cfg, &out);
  if (err != ESP_OK || !out.width || !out.height || out.width > W ||
      out.height > VH) {
    ended = true;
    set_play(false);
    state("Use baseline JPEG <= 240x180");
    ESP_LOGW("MJPEG", "Decode failed: %s", esp_err_to_name(err));
    return;
  }
  // RGB565 rows are tightly packed. Clear the old cache before reusing
  // descriptor.
  lv_image_cache_drop(&frame);
  frame.header.magic = LV_IMAGE_HEADER_MAGIC;
  frame.header.cf = LV_COLOR_FORMAT_RGB565;
  frame.header.w = out.width;
  frame.header.h = out.height;
  frame.header.stride = out.width * 2;
  frame.data_size = out.width * out.height * 2;
  frame.data = pixels;
  lv_image_set_src(image, &frame);
  lv_obj_center(image);
  lv_obj_invalidate(image);
  ++frames;
  long pos = ftell(file);
  if (file_size > 0 && pos >= 0)
    lv_bar_set_value(progress, (int)((int64_t)pos * 1000 / file_size),
                     LV_ANIM_OFF);
  char text[64];
  snprintf(text, sizeof(text), "Frame %u | %u:%02u", frames, frames / FPS / 60,
           frames / FPS % 60);
  state(text);
}
static void player(size_t i) {
  if (i >= names.size())
    return;
  current = names[i];
  clear();
  header(current.c_str(), back_browser);
  auto *view = panel(root, 0, 43, W, VH, 0x000000);
  image = lv_image_create(view);
  lv_obj_center(image);
  status = label(root, "Opening...", 8, 228, 224);
  progress = lv_bar_create(root);
  lv_obj_set_pos(progress, 8, 252);
  lv_obj_set_size(progress, 224, 5);
  lv_bar_set_range(progress, 0, 1000);
  btn(root, LV_SYMBOL_PREV, 6, 272, 52, 40, restart_cb);
  auto *p = btn(root, LV_SYMBOL_PLAY, 64, 272, 52, 40, play_cb);
  play_label = lv_obj_get_child(p, 0);
  btn(root, LV_SYMBOL_STOP, 122, 272, 52, 40, stop_cb);
  auto *l = btn(root, "Loop", 180, 272, 54, 40, loop_cb);
  lv_obj_set_style_bg_color(l, lv_color_hex(loop ? 0x22794c : 0x26394f), 0);
  std::string path = std::string(ROOT) + "/" + current;
  file = fopen(path.c_str(), "rb");
  if (!file) {
    state("Cannot open file");
    return;
  }
  if (fseek(file, 0, SEEK_END) != 0 || (file_size = ftell(file)) <= 0 ||
      fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    file = nullptr;
    state("Empty or unreadable file");
    return;
  }
  jpeg = (uint8_t *)heap_caps_malloc(JPEG_CAP,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pixels =
      (uint8_t *)heap_caps_malloc(PIX_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!jpeg || !pixels) {
    free(jpeg);
    free(pixels);
    jpeg = pixels = nullptr;
    fclose(file);
    file = nullptr;
    state("Not enough PSRAM");
    return;
  }
  setvbuf(file, nullptr, _IOFBF, 8192);
  frames = 0;
  ended = false;
  set_play(true);
  timer = lv_timer_create(tick, 1000 / FPS, nullptr);
  if (!timer) {
    set_play(false);
    state("Timer allocation failed");
  }
}
} // namespace
extern "C" void mjpeg_player_close(void) {
  if (root) {
    release_playback();
    lv_obj_delete(root);
    root = nullptr;
  } else
    release_playback();
}
extern "C" void mjpeg_player_create(lv_obj_t *parent, void (*back)(void)) {
  mjpeg_player_close();
  exit_app = back;
  root = panel(parent, 0, 0, W, H, 0x080c12);
  lv_obj_add_event_cb(root, root_deleted, LV_EVENT_DELETE, nullptr);
  browser();
}
