#include "display.h"
#include "pin_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include <assert.h>

extern "C" {
#include "esp_lcd_sh8601.h"
}

#define LVGL_BUF_HEIGHT  (LCD_V_RES / 8)
#define LVGL_TICK_MS     2
#define LVGL_TASK_STACK  (8 * 1024)
#define LVGL_TASK_PRIO   2

static SemaphoreHandle_t lvgl_mux = NULL;
static esp_lcd_panel_io_handle_t panel_io = NULL;
static esp_lcd_panel_handle_t panel = NULL;
static lv_disp_t *disp_handle = NULL;

// CO5300 AMOLED init (matches the 1.75 reference CO5300 sequence)
static const sh8601_lcd_init_cmd_t lcd_init_cmds[] = {
    {0x11, (uint8_t []){0x00}, 0, 80},
    {0xC4, (uint8_t []){0x80}, 1, 0},
    {0x35, (uint8_t []){0x00}, 1, 0},
    {0x53, (uint8_t []){0x20}, 1, 1},
    {0x63, (uint8_t []){0xFF}, 1, 1},
    {0x51, (uint8_t []){0x00}, 1, 1},
    {0x29, (uint8_t []){0x00}, 0, 10},
    {0x51, (uint8_t []){0xFF}, 1, 0},
};

static bool flush_ready_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx) {
    lv_disp_flush_ready((lv_disp_drv_t *)ctx);
    return false;
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *cmap) {
    esp_lcd_panel_handle_t ph = (esp_lcd_panel_handle_t)drv->user_data;
    esp_lcd_panel_draw_bitmap(ph, area->x1 + LCD_X_OFFSET, area->y1,
                              area->x2 + LCD_X_OFFSET + 1, area->y2 + 1, cmap);
}

static void rounder_cb(lv_disp_drv_t *drv, lv_area_t *area) {
    area->x1 = (area->x1 >> 1) << 1;
    area->y1 = (area->y1 >> 1) << 1;
    area->x2 = ((area->x2 >> 1) << 1) + 1;
    area->y2 = ((area->y2 >> 1) << 1) + 1;
}

static void tick_cb(void *arg) { lv_tick_inc(LVGL_TICK_MS); }

static void lvgl_task(void *arg) {
    uint32_t d = 5;
    for (;;) {
        if (lvgl_lock(-1)) { d = lv_timer_handler(); lvgl_unlock(); }
        if (d > 500) d = 500; else if (d < 1) d = 1;
        vTaskDelay(pdMS_TO_TICKS(d));
    }
}

bool lvgl_lock(int timeout_ms) {
    TickType_t t = timeout_ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(lvgl_mux, t) == pdTRUE;
}
void lvgl_unlock(void) { xSemaphoreGive(lvgl_mux); }

void display_set_rotation(int deg) {
    lv_disp_rot_t rot;
    switch (deg) {
        case 0:   rot = LV_DISP_ROT_NONE; break;
        case 90:  rot = LV_DISP_ROT_90;   break;
        case 180: rot = LV_DISP_ROT_180;  break;
        case 270: rot = LV_DISP_ROT_270;  break;
        default:  return;  // ignore invalid values
    }
    if (!disp_handle) return;
    if (lvgl_lock(-1)) {
        lv_disp_set_rotation(disp_handle, rot);
        lvgl_unlock();
    }
}

void display_init(touch_read_fn_t touch_read_cb) {
    static lv_disp_draw_buf_t disp_buf;
    static lv_disp_drv_t disp_drv;

    const spi_bus_config_t bus_cfg = SH8601_PANEL_BUS_QSPI_CONFIG(
        LCD_SCLK, LCD_DATA0, LCD_DATA1, LCD_DATA2, LCD_DATA3,
        LCD_H_RES * LVGL_BUF_HEIGHT * LCD_BPP / 8);
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    const esp_lcd_panel_io_spi_config_t io_cfg = SH8601_PANEL_IO_QSPI_CONFIG(
        LCD_CS, flush_ready_cb, &disp_drv);
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &panel_io));

    sh8601_vendor_config_t vendor_cfg = {
        .init_cmds = lcd_init_cmds,
        .init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]),
        .flags = { .use_qspi_interface = 1 },
    };
    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = LCD_RST;
    panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_cfg.bits_per_pixel = LCD_BPP;
    panel_cfg.vendor_config = &vendor_cfg;
    ESP_ERROR_CHECK(esp_lcd_new_panel_sh8601(panel_io, &panel_cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    lv_init();
    lv_color_t *b1 = (lv_color_t *)heap_caps_malloc(LCD_H_RES * LVGL_BUF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_DMA);
    lv_color_t *b2 = (lv_color_t *)heap_caps_malloc(LCD_H_RES * LVGL_BUF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_DMA);
    assert(b1 && b2);
    lv_disp_draw_buf_init(&disp_buf, b1, b2, LCD_H_RES * LVGL_BUF_HEIGHT);

    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = LCD_H_RES;
    disp_drv.ver_res = LCD_V_RES;
    disp_drv.flush_cb = flush_cb;
    disp_drv.rounder_cb = rounder_cb;
    disp_drv.draw_buf = &disp_buf;
    disp_drv.user_data = panel;
    disp_drv.sw_rotate = 1;   // enable LVGL software rotation (see display_set_rotation)
    disp_handle = lv_disp_drv_register(&disp_drv);
    lv_disp_t *disp = disp_handle;

    if (touch_read_cb) {
        static lv_indev_drv_t indev_drv;
        lv_indev_drv_init(&indev_drv);
        indev_drv.type = LV_INDEV_TYPE_POINTER;
        indev_drv.disp = disp;
        indev_drv.read_cb = touch_read_cb;
        lv_indev_drv_register(&indev_drv);
    }

    const esp_timer_create_args_t targs = { .callback = tick_cb, .name = "lvgl_tick" };
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&targs, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, LVGL_TICK_MS * 1000));

    lvgl_mux = xSemaphoreCreateMutex();
    assert(lvgl_mux);
    xTaskCreate(lvgl_task, "LVGL", LVGL_TASK_STACK, NULL, LVGL_TASK_PRIO, NULL);
}
