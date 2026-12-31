/*
 * Project Anastasia - Tab5 Launcher OS  (ESP32-P4, M5Stack Tab5)
 *
 * Hardware bring-up + input. The UI itself lives in anastasia_ui.c (pure LVGL,
 * also used by the desktop simulator). Touch follows M5Stack's own factory
 * method (M5Tab5-UserDemo): read the touch controller directly and POLL it,
 * rather than relying on esp_lvgl_port's input device (which, on this board's
 * no-usable-interrupt touch, does not poll reliably). We feed LVGL the raw
 * controller coordinates and let the display's 90-degree rotation map them to
 * the 1280x720 landscape canvas.
 *
 * MIT licensed.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "nvs_flash.h"
#include "bsp/esp-bsp.h"
#include "esp_lcd_touch.h"
#include "lvgl.h"
#include "anastasia_ui.h"

static const char *TAG = "anastasia";
static esp_lcd_touch_handle_t s_touch = NULL;

/* Our own LVGL input device: poll the touch controller directly and return the
 * raw panel coordinates. LVGL's display rotation (90) maps them to the screen,
 * which matches M5's factory transform (screen_x = max-rawY, screen_y = rawX). */
static void touch_read_cb(lv_indev_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    uint16_t x[1] = {0}, y[1] = {0}, str[1] = {0};
    uint8_t cnt = 0;
    if (s_touch && esp_lcd_touch_read_data(s_touch) == ESP_OK &&
        esp_lcd_touch_get_coordinates(s_touch, x, y, str, &cnt, 1) && cnt > 0) {
        data->point.x = x[0];
        data->point.y = y[0];
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* Replace the BSP/esp_lvgl_port input device with a polled one. */
static void touch_setup(lv_display_t *disp)
{
    lv_indev_t *bsp_iv = bsp_display_get_input_dev();
    if (bsp_iv) {
        void *dd = lv_indev_get_driver_data(bsp_iv);     /* touch handle = first member */
        if (dd) s_touch = *(esp_lcd_touch_handle_t *)dd;
        lv_indev_enable(bsp_iv, false);                  /* stop the BSP's indev */
    }

    /* WAKE THE GT911. The official BSP builds the touch handle with
     * int_gpio_num = GPIO_NUM_NC, which makes esp_lcd_touch_exit_sleep() a
     * no-op -- so the controller sits in low-power sleep and reports touches
     * slowly and intermittently (the "delay + cooldown" we kept chasing).
     * M5's factory firmware sets the real INT pin (GPIO23) and calls
     * exit_sleep; replicate that on the existing handle. */
    if (s_touch) {
        s_touch->config.int_gpio_num = BSP_LCD_TOUCH_INT;   /* GPIO_NUM_23 */
        esp_err_t wr = esp_lcd_touch_exit_sleep(s_touch);
        ESP_LOGI(TAG, "GT911 exit_sleep: %s", esp_err_to_name(wr));
    }
    lv_indev_t *iv = lv_indev_create();
    lv_indev_set_type(iv, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(iv, touch_read_cb);
    lv_indev_set_display(iv, disp);
    lv_indev_set_mode(iv, LV_INDEV_MODE_TIMER);
    lv_timer_t *rt = lv_indev_get_read_timer(iv);
    if (rt) lv_timer_set_period(rt, 16);                 /* poll ~60Hz */

    ESP_LOGI(TAG, "touch: polled indev @60Hz, handle=%p", (void *)s_touch);
}

static void ota_mark_valid(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(running, &st) == ESP_OK &&
        st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size   = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = true,
        .flags = { .buff_dma = true, .buff_spiram = false, .sw_rotate = true },
    };
    cfg.lvgl_port_cfg.task_max_sleep_ms = 10;
    lv_display_t *disp = bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();

    if (bsp_display_lock(1000)) {
        /* Landscape, battery in the right hand (keyboard on the bottom edge). */
        lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_90);
        touch_setup(disp);
        anastasia_build_ui();
        bsp_display_unlock();
    }

    ota_mark_valid();
    ESP_LOGI(TAG, "Anastasia up.");
}
