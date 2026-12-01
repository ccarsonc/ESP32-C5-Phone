#include "my_files.hpp"
#include "my_files_config.hpp"
#include "esp_err.h"
/* Reuse the current MyFiles mount; never initialize SPI or format here. */
extern "C" esp_err_t mybt_sd_mount(void) {
    return my_files_is_mounted() ? ESP_OK : my_files_mount();
}
extern "C" const char *mybt_sd_root(void) { return MY_FILES_SD_ROOT; }
extern "C" bool mybt_sd_mounted(void) { return my_files_is_mounted(); }
