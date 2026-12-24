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
/* r4.0.1：禁止再开 PSRAM XIP。应用 .text+.rodata 约 9.4 MB，大于 8 MB PSRAM，开着会在 esp_psram 初始化时 abort。
 * 构建后 tools/check_xip.py 也会按 ELF 实际段大小再核一次。 */
#if CONFIG_SPIRAM_XIP_FROM_PSRAM || CONFIG_SPIRAM_FETCH_INSTRUCTIONS || CONFIG_SPIRAM_RODATA
#error "Kobi：应用代码+只读数据大于 PSRAM，不能开 SPIRAM_XIP_FROM_PSRAM / FETCH_INSTRUCTIONS / RODATA（见 sdkconfig.defaults）"
#endif

#include "esp_pm.h"
#include "esp_heap_caps.h"
#include "kres.h"
#include "kobi_r3.h"
void hal_voice_init(void);   /* r4：hal_esp.c，注册 kobi_voice 音频操作（声明见 hal_priv.h） */
static const char *TAG = "kobi";
void hal_esp_init(void);
void hal_esp_post_ui(void);
void hal_boot_begin(void);
void hal_boot_stage(int stage);
bool hal_boot_safe_mode(void);
void hal_health_degrade(uint32_t bit);   /* r4.1：可选外设初始化失败 → /info.health.degraded（不阻止 OTA 确认） */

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

/* r3：每一步记录启动阶段（RTC 保留内存 + NVS）；I²C / 扩展器 / 可选传感器失败不再中止启动；连续 3 次异常进入安全模式 */
void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r != ESP_OK) ESP_LOGE(TAG, "NVS unavailable (%s), preserving existing partitions",esp_err_to_name(r));
    hal_boot_begin();
    bool safe = hal_boot_safe_mode();
#if CONFIG_PM_ENABLE
    esp_pm_config_t pm = {.max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = false};   /* 动态调频；不开自动浅睡（触摸与 SPI 屏时序待板测） */
    if (esp_pm_configure(&pm) != ESP_OK) ESP_LOGW(TAG, "电源管理配置失败");
#endif
    hal_boot_stage(BS_I2C);
    if (bsp_i2c_init() != ESP_OK) ESP_LOGE(TAG, "I2C 初始化失败（继续启动，传感器不可用）");
    hal_boot_stage(BS_EXPANDER);
    if (bsp_io_expander_init() != ESP_OK) ESP_LOGE(TAG, "IO 扩展器初始化失败（继续启动）");
    bsp_display_brightness_init();                       /* 背光先保持关闭 */
    /* r4.3.1 P0：Wi-Fi 驱动提前到显示 / 音频之前初始化。它的静态收发缓冲必须在内部 SRAM，
     * r4.3 放在最后，内部堆被 LVGL DMA 缓冲、任务栈、I2S 先吃掉 → esf_buf_setup_static: alloc eb fail（真机日志）。 */
    hal_boot_stage(BS_WIFI);
    if (bsp_wifi_init() != ESP_OK) ESP_LOGW(TAG, "Wi-Fi 驱动不可用");
    hal_boot_stage(BS_SD);
    if (bsp_sdcard_mount() != ESP_OK) ESP_LOGW(TAG, "SD 卡未挂载");   /* 先让 SD 进入 SPI 模式，再开始 LCD 总线通信 */
    bsp_user_button_init();
    bool flip = read_flip();

    hal_boot_stage(BS_DISPLAY);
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
    if (!disp) { ESP_LOGE(TAG, "显示启动失败（启动阶段已记录，见串口）"); return; }
    esp_lcd_panel_handle_t panel; esp_lcd_panel_io_handle_t io;
    if (bsp_display_new(NULL, &panel, &io) == ESP_OK) {
        esp_lcd_panel_swap_xy(panel, true);
        esp_lcd_panel_mirror(panel, CONFIG_KOBI_LCD_MIRROR_X ^ flip, CONFIG_KOBI_LCD_MIRROR_Y ^ flip);
    }
    hal_boot_stage(BS_AUDIO);
    bsp_board_pa_set(false);
    if (!bsp_audio_codec_speaker_init()) { ESP_LOGW(TAG, "ES8311 不可用"); hal_health_degrade(8); }
    hal_boot_stage(BS_SENSORS);
    if (bsp_rtc_init() != ESP_OK) { ESP_LOGW(TAG, "PCF85063 不可用"); hal_health_degrade(4); }
    if (!safe) {
        if (bsp_imu_init() != ESP_OK) { ESP_LOGW(TAG, "QMI8658 不可用"); hal_health_degrade(1); }
        if (bsp_environment_init() != ESP_OK) { ESP_LOGW(TAG, "SHTC3 不可用"); hal_health_degrade(2); }
    } else ESP_LOGW(TAG, "安全模式：跳过可选传感器");
    hal_boot_stage(BS_HAL);
    hal_esp_init();
    hal_voice_init();

    hal_boot_stage(BS_UI);
    if (bsp_display_lock(UINT32_MAX)) {
        extern bool hal_delivery_init(void);
        if (!hal_delivery_init()) {bsp_display_unlock(); ESP_LOGE(TAG,"UI delivery unavailable"); return;}
        kui_start();
        if (!KOBI) {
            bsp_display_unlock();
            ESP_LOGE(TAG, "角色画布分配失败，停止启动并保留 OTA 回滚状态");
            return;
        }
        { extern void hal_ui_boost(bool on); hal_ui_boost(true); }   /* r4.3.1：亮屏期间 CPU 满频（见 hal_backlight_set） */
        boot_start(NULL);
        bsp_display_unlock();
    } else {
        ESP_LOGE(TAG, "无法取得显示锁，停止启动并保留 OTA 回滚状态");
        return;
    }
    bsp_display_show();
    hal_esp_post_ui();
    ESP_LOGI(TAG, "Kobi OS %s 已启动 · 字库 %s（%d 个）· 内部 RAM %u B（最大块 %u）", KOBI_FW_VERSION, kres_status_name(kres_status()), kres_font_count(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
