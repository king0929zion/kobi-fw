/* Kobi OS 固件入口（微雪 ESP32-C5-Touch-LCD-2.8）
 * 启动顺序沿用官方 BSP 的 bsp_init()：I2C → CH32V003 → 背光关 → NVS → SD → 显示/触摸 → 按键 → 音频 → RTC → IMU → SHTC3 → Wi-Fi，
 * 区别只在于显示按 320×240 横屏启动（LVGL 旋转 90° + ST7789 MADCTL 交换/镜像 + 触摸坐标映射）。 */
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_lcd_panel_ops.h"
#include "kui.h"
#include "sdkconfig.h"

static const char *TAG = "kobi";
void hal_esp_init(void);
void hal_esp_post_ui(void);

static bool read_flip(void)
{
    nvs_handle_t h; int32_t v = 0;
    if (nvs_open("kobi", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, "flip", &v); nvs_close(h); }
    return v != 0;
}
static void __attribute__((unused)) write_flip(bool f)
{
    nvs_handle_t h;
    if (nvs_open("kobi", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "flip", f); nvs_commit(h); nvs_close(h); }
}

void app_main(void)
{
    ESP_ERROR_CHECK(bsp_i2c_init());
    ESP_ERROR_CHECK(bsp_io_expander_init());
    bsp_display_brightness_init();                       /* 背光先保持关闭 */
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
    if (bsp_sdcard_mount() != ESP_OK) ESP_LOGW(TAG, "SD 卡未挂载");   /* 先让 SD 进入 SPI 模式，再开始 LCD 总线通信 */
    bsp_user_button_init();
    /* 屏幕方向翻转（存 NVS kobi/flip）：开机后长按 BOOT 2 秒切换并重启，见 hal_esp.c。
     * 不在复位时检测 BOOT：GPIO28 是下载模式引脚，复位瞬间按住会进入下载模式。 */
    bool flip = read_flip();

    bsp_display_cfg_t cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_90,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
        .touch_flags = {
            .swap_xy = CONFIG_KOBI_TOUCH_SWAP_XY,
            .mirror_x = CONFIG_KOBI_TOUCH_MIRROR_X ^ flip,
            .mirror_y = CONFIG_KOBI_TOUCH_MIRROR_Y ^ flip,
        },
    };
    cfg.lv_adapter_cfg.task_stack_size = 10 * 1024;
    lv_display_t *disp = bsp_display_start_with_config(&cfg);
    if (!disp) { ESP_LOGE(TAG, "显示启动失败"); return; }
    /* SPI 屏旋转由面板 MADCTL 完成（适配层不处理 SPI 旋转） */
    esp_lcd_panel_handle_t panel; esp_lcd_panel_io_handle_t io;
    if (bsp_display_new(NULL, &panel, &io) == ESP_OK) {
        esp_lcd_panel_swap_xy(panel, true);
        esp_lcd_panel_mirror(panel, CONFIG_KOBI_LCD_MIRROR_X ^ flip, CONFIG_KOBI_LCD_MIRROR_Y ^ flip);
    }
    bsp_board_pa_set(false);
    if (!bsp_audio_codec_speaker_init()) ESP_LOGW(TAG, "ES8311 不可用");
    if (bsp_rtc_init() != ESP_OK) ESP_LOGW(TAG, "PCF85063 不可用");
    if (bsp_imu_init() != ESP_OK) ESP_LOGW(TAG, "QMI8658 不可用");
    if (bsp_environment_init() != ESP_OK) ESP_LOGW(TAG, "SHTC3 不可用");
    if (bsp_wifi_init() != ESP_OK) ESP_LOGW(TAG, "Wi-Fi 驱动不可用");
    hal_esp_init();

    if (bsp_display_lock(UINT32_MAX)) {
        kui_start();
        boot_start(NULL);
        bsp_display_unlock();
    }
    bsp_display_show();
    hal_esp_post_ui();
    ESP_LOGI(TAG, "Kobi OS 已启动");
}
