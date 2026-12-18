/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "atoms3r_hal/display.h"

#include "atoms3r_hal/board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "display";

#define LCD_HOST SPI3_HOST
#define LCD_HZ (40 * 1000 * 1000)
/* The largest flush LVGL sends: a quarter of the screen (see main/ui.c). */
#define LCD_MAX_TRANSFER (ATOMS3R_LCD_W * ATOMS3R_LCD_H / 4 * 2)

typedef struct {
    uint8_t cmd;
    uint8_t len;
    uint8_t data[16];
    uint16_t delay_ms;
} init_cmd_t;

/* Init lists from M5GFX (MIT, M5Stack / LovyanGFX): Panel_GC9107 in
 * lgfx/v1/panel/Panel_GC9A01.hpp and Panel_ST7735S in Panel_ST7735.hpp.
 * Geometry from M5GFX's AtomS3R board data, with the offsets its
 * setRotation() works out for the board's offset_rotation. Pixel format,
 * orientation and inversion follow the list, as M5GFX sends them. */
#if CONFIG_FRIDGE_PANEL_ST7735
static const init_cmd_t s_init[] = {
    {0x01, 0, {0}, 150},                                   /* SWRESET */
    {0x11, 0, {0}, 500},                                   /* SLPOUT */
    {0xB1, 3, {0x01, 0x2C, 0x2D}, 0},                      /* FRMCTR1 */
    {0xB2, 3, {0x01, 0x2C, 0x2D}, 0},                      /* FRMCTR2 */
    {0xB3, 6, {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D}, 0},    /* FRMCTR3 */
    {0xB4, 1, {0x07}, 0},                                  /* INVCTR */
    {0xC0, 3, {0xA2, 0x02, 0x84}, 0},                      /* PWCTR1 */
    {0xC1, 1, {0xC5}, 0},                                  /* PWCTR2 */
    {0xC2, 2, {0x0A, 0x00}, 0},                            /* PWCTR3 */
    {0xC3, 2, {0x8A, 0x2A}, 0},                            /* PWCTR4 */
    {0xC4, 2, {0x8A, 0xEE}, 0},                            /* PWCTR5 */
    {0xC5, 1, {0x0E}, 0},                                  /* VMCTR1 */
    {0xE0, 16, {0x02, 0x1c, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2d, 0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10}, 0},
    {0xE1, 16, {0x03, 0x1d, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D, 0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10}, 0},
    {0x13, 0, {0}, 10},                                    /* NORON */
    {0x29, 0, {0}, 100},                                   /* DISPON */
};
static const char *const PANEL_NAME = "ST7735S";
/* 132x162 controller RAM (ST7735S datasheet). Unflipped the window sits at
 * (2, 3); turned by 180 degrees the margins swap sides: 132-128-2 = 2 and
 * 162-128-3 = 31. Not checked on a unit, the board here has a GC9107. */
#if CONFIG_FRIDGE_LCD_FLIP
#define LCD_X_OFS 2
#define LCD_Y_OFS 31
#define LCD_MADCTL 0x08 /* BGR */
#else
#define LCD_X_OFS 2
#define LCD_Y_OFS 3
#define LCD_MADCTL 0xC8 /* MX | MY | BGR */
#endif
#define LCD_INVERT 1
#else
static const init_cmd_t s_init[] = {
    {0xFE, 0, {0}, 5},
    {0xEF, 0, {0}, 5},
    {0xB0, 1, {0xC0}, 0},
    {0xB2, 1, {0x2F}, 0},
    {0xB3, 1, {0x03}, 0},
    {0xB6, 1, {0x19}, 0},
    {0xB7, 1, {0x01}, 0},
    {0xAC, 1, {0xCB}, 0},
    {0xAB, 1, {0x0E}, 0},
    {0xB4, 1, {0x04}, 0},
    {0xA8, 1, {0x19}, 0},
    {0xB8, 1, {0x08}, 0},
    {0xE8, 1, {0x24}, 0},
    {0xE9, 1, {0x48}, 0},
    {0xEA, 1, {0x22}, 0},
    {0xC6, 1, {0x30}, 0},
    {0xC7, 1, {0x18}, 0},
    {0xF0, 14, {0x01, 0x2b, 0x23, 0x3c, 0xb7, 0x12, 0x17, 0x60, 0x00, 0x06, 0x0c, 0x17, 0x12, 0x1f}, 0},
    {0xF1, 14, {0x05, 0x2e, 0x2d, 0x44, 0xd6, 0x15, 0x17, 0xa0, 0x02, 0x0d, 0x0d, 0x1a, 0x18, 0x1f}, 0},
    {0x11, 0, {0}, 120}, /* SLPOUT */
    {0x29, 0, {0}, 0},   /* DISPON */
};
static const char *const PANEL_NAME = "GC9107";
/* 128x160 controller RAM, the visible part from row 32. Turned by 180
 * degrees the rows count from the other end, so it starts at row 0. */
#define LCD_X_OFS 0
#if CONFIG_FRIDGE_LCD_FLIP
#define LCD_Y_OFS 0
#define LCD_MADCTL 0xC8 /* MX | MY | BGR */
#else
#define LCD_Y_OFS 32
#define LCD_MADCTL 0x08 /* BGR */
#endif
#define LCD_INVERT 0
#endif

#define CMD_CASET 0x2A
#define CMD_RASET 0x2B
#define CMD_RAMWR 0x2C
#define CMD_MADCTL 0x36
#define CMD_COLMOD 0x3A
#define CMD_INVOFF 0x20
#define CMD_INVON 0x21
#define COLMOD_RGB565 0x55

/* LP5562 registers (TI datasheet; the sequence M5GFX uses for the AtomS3R). */
#define LP5562_ENABLE 0x00
#define LP5562_ENABLE_CHIP_EN 0x40
#define LP5562_CONFIG 0x08
#define LP5562_CONFIG_INT_CLK 0x01
#define LP5562_W_PWM 0x0E
#define LP5562_LED_MAP 0x70

static esp_lcd_panel_io_handle_t s_io;
static i2c_master_dev_handle_t s_lp5562;
static atoms3r_flush_done_cb_t s_done_cb;
static void *s_done_ctx;

static bool on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    if (s_done_cb) {
        s_done_cb(s_done_ctx);
    }
    return false;
}

static esp_err_t lp5562_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_lp5562, buf, sizeof(buf), 50);
}

static esp_err_t backlight_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1,
        .sda_io_num = ATOMS3R_PIN_I2C_SDA,
        .scl_io_num = ATOMS3R_PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "i2c bus");
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ATOMS3R_LP5562_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev_cfg, &s_lp5562), TAG, "lp5562 device");
    ESP_RETURN_ON_ERROR(lp5562_write(LP5562_ENABLE, LP5562_ENABLE_CHIP_EN), TAG, "lp5562 enable");
    vTaskDelay(pdMS_TO_TICKS(1)); /* the chip needs 500 us after enable */
    ESP_RETURN_ON_ERROR(lp5562_write(LP5562_CONFIG, LP5562_CONFIG_INT_CLK), TAG, "lp5562 config");
    /* Every channel from its PWM register, none from the program engines. */
    ESP_RETURN_ON_ERROR(lp5562_write(LP5562_LED_MAP, 0x00), TAG, "lp5562 map");
    return lp5562_write(LP5562_W_PWM, 0);
}

esp_err_t atoms3r_backlight_set(uint8_t level)
{
    if (!s_lp5562) {
        return ESP_ERR_INVALID_STATE;
    }
    return lp5562_write(LP5562_W_PWM, level);
}

esp_err_t atoms3r_display_init(atoms3r_flush_done_cb_t done_cb, void *ctx)
{
    s_done_cb = done_cb;
    s_done_ctx = ctx;

    /* The backlight stays dark until the first frame is drawn; a panel with
     * a dead LED driver is still worth running, so this is not fatal. */
    esp_err_t err = backlight_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LP5562 backlight: %s", esp_err_to_name(err));
    }

    gpio_config_t rst = {
        .pin_bit_mask = 1ULL << ATOMS3R_PIN_LCD_RST,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&rst), TAG, "reset pin");
    gpio_set_level(ATOMS3R_PIN_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(ATOMS3R_PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    spi_bus_config_t bus = {
        .mosi_io_num = ATOMS3R_PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = ATOMS3R_PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_MAX_TRANSFER,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

    esp_lcd_panel_io_spi_config_t io = {
        .cs_gpio_num = ATOMS3R_PIN_LCD_CS,
        .dc_gpio_num = ATOMS3R_PIN_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = LCD_HZ,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_color_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io, &s_io), TAG, "panel io");

    for (size_t i = 0; i < sizeof(s_init) / sizeof(s_init[0]); i++) {
        const init_cmd_t *c = &s_init[i];
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, c->cmd, c->len ? c->data : NULL, c->len), TAG,
                            "init 0x%02x", c->cmd);
        if (c->delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
        }
    }
    const uint8_t colmod = COLMOD_RGB565;
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, CMD_COLMOD, &colmod, 1), TAG, "colmod");
    const uint8_t madctl = LCD_MADCTL;
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, CMD_MADCTL, &madctl, 1), TAG, "madctl");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, LCD_INVERT ? CMD_INVON : CMD_INVOFF, NULL, 0), TAG,
                        "invert");
    ESP_LOGI(TAG, "%s %dx%d ready", PANEL_NAME, ATOMS3R_LCD_W, ATOMS3R_LCD_H);
    return ESP_OK;
}

void atoms3r_display_flush(int x, int y, int w, int h, const void *pixels)
{
    const int x1 = x + LCD_X_OFS, x2 = x1 + w - 1;
    const int y1 = y + LCD_Y_OFS, y2 = y1 + h - 1;
    const uint8_t col[4] = {(uint8_t)(x1 >> 8), (uint8_t)x1, (uint8_t)(x2 >> 8), (uint8_t)x2};
    const uint8_t row[4] = {(uint8_t)(y1 >> 8), (uint8_t)y1, (uint8_t)(y2 >> 8), (uint8_t)y2};
    esp_lcd_panel_io_tx_param(s_io, CMD_CASET, col, sizeof(col));
    esp_lcd_panel_io_tx_param(s_io, CMD_RASET, row, sizeof(row));
    esp_lcd_panel_io_tx_color(s_io, CMD_RAMWR, pixels, (size_t)w * h * 2);
}
