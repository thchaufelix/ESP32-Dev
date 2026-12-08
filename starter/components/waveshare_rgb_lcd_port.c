/*
 * Adapted from Waveshare ESP32-S3-Touch-LCD-7 09_lvgl_v9_demo for ESP-IDF 6.x
 * (new i2c_master + RGB panel config without bits_per_pixel / *_trans_align).
 */

#include "waveshare_rgb_lcd_port.h"

#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "lcd_port";
static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_ch422g_mode_dev = NULL;
static i2c_master_dev_handle_t s_ch422g_io_dev = NULL;
static SemaphoreHandle_t s_ch422g_mu = NULL;

/* Keep DOUBLE_FULL framebuffers across panel_del so idle-dim wake does not
 * need a fresh 1.5 MB SPIRAM DMA alloc beside the GIF canvases. */
#define RGB_FB_ALIGN 128
static void *s_keep_fb[ESP_RGB_LCD_PANEL_MAX_FB_NUM];
static uint8_t s_keep_fb_count;
static size_t s_keep_fb_size;

static esp_err_t rgb_keep_framebuffers(uint8_t num_fbs)
{
    const size_t fb_size = (size_t)EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES *
                           (EXAMPLE_RGB_DATA_WIDTH / 8);
    if (num_fbs == 0 || num_fbs > ESP_RGB_LCD_PANEL_MAX_FB_NUM) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_keep_fb_count == num_fbs && s_keep_fb_size == fb_size) {
        return ESP_OK;
    }
    for (int i = 0; i < ESP_RGB_LCD_PANEL_MAX_FB_NUM; i++) {
        if (s_keep_fb[i] != NULL) {
            free(s_keep_fb[i]);
            s_keep_fb[i] = NULL;
        }
    }
    s_keep_fb_count = 0;
    s_keep_fb_size = 0;
    for (uint8_t i = 0; i < num_fbs; i++) {
        s_keep_fb[i] = heap_caps_aligned_calloc(RGB_FB_ALIGN, 1, fb_size,
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (s_keep_fb[i] == NULL) {
            ESP_LOGE(TAG, "persistent fb[%u] %u bytes failed (psram free=%u largest=%u)",
                     i, (unsigned)fb_size,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
            for (uint8_t j = 0; j < i; j++) {
                free(s_keep_fb[j]);
                s_keep_fb[j] = NULL;
            }
            return ESP_ERR_NO_MEM;
        }
    }
    s_keep_fb_count = num_fbs;
    s_keep_fb_size = fb_size;
    ESP_LOGI(TAG, "persistent RGB FBs: %u x %u bytes", num_fbs, (unsigned)fb_size);
    return ESP_OK;
}

static esp_err_t i2c_master_init_if_needed(void)
{
    if (s_i2c_bus != NULL) {
        return ESP_OK;
    }

    const i2c_master_bus_config_t bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .i2c_port = I2C_MASTER_PORT_NUM,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    return i2c_new_master_bus(&bus_config, &s_i2c_bus);
}

static esp_err_t ch422g_init_devices_if_needed(void)
{
    esp_err_t err = i2c_master_init_if_needed();
    if (err != ESP_OK) {
        return err;
    }
    if (s_ch422g_mu == NULL) {
        s_ch422g_mu = xSemaphoreCreateMutex();
        if (s_ch422g_mu == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_ch422g_mode_dev == NULL) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x24,
            .scl_speed_hz = I2C_MASTER_FREQ_HZ,
        };
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_ch422g_mode_dev);
        if (err != ESP_OK) {
            return err;
        }
    }
    if (s_ch422g_io_dev == NULL) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x38,
            .scl_speed_hz = I2C_MASTER_FREQ_HZ,
        };
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_ch422g_io_dev);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t ch422g_write_exio(uint8_t value)
{
    esp_err_t err = ch422g_init_devices_if_needed();
    if (err != ESP_OK) {
        return err;
    }
    if (xSemaphoreTake(s_ch422g_mu, pdMS_TO_TICKS(I2C_MASTER_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    uint8_t mode_val = 0x01;
    err = i2c_master_transmit(s_ch422g_mode_dev, &mode_val, 1, I2C_MASTER_TIMEOUT_MS);
    if (err == ESP_OK) {
        err = i2c_master_transmit(s_ch422g_io_dev, &value, 1, I2C_MASTER_TIMEOUT_MS);
    }
    xSemaphoreGive(s_ch422g_mu);
    return err;
}

#if CONFIG_EXAMPLE_LCD_TOUCH_CONTROLLER_GT911
static esp_err_t touch_reset_gpio_init(void)
{
    const gpio_config_t io_conf = {
        .pin_bit_mask = GPIO_INPUT_PIN_SEL,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&io_conf);
}

static esp_err_t waveshare_esp32_s3_touch_reset(void)
{
    esp_err_t err = ch422g_init_devices_if_needed();
    if (err != ESP_OK) {
        return err;
    }
    ESP_ERROR_CHECK(touch_reset_gpio_init());
    if (xSemaphoreTake(s_ch422g_mu, pdMS_TO_TICKS(I2C_MASTER_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    uint8_t mode_val = 0x01;
    uint8_t write_buf = 0x2C;
    err = i2c_master_transmit(s_ch422g_mode_dev, &mode_val, 1, I2C_MASTER_TIMEOUT_MS);
    if (err == ESP_OK) {
        err = i2c_master_transmit(s_ch422g_io_dev, &write_buf, 1, I2C_MASTER_TIMEOUT_MS);
    }
    if (err == ESP_OK) {
        esp_rom_delay_us(100 * 1000);
        gpio_set_level(EXAMPLE_TOUCH_RESET_GPIO, 0);
        esp_rom_delay_us(100 * 1000);
        write_buf = 0x2E;
        err = i2c_master_transmit(s_ch422g_io_dev, &write_buf, 1, I2C_MASTER_TIMEOUT_MS);
    }
    xSemaphoreGive(s_ch422g_mu);
    if (err == ESP_OK) {
        esp_rom_delay_us(200 * 1000);
    }
    return err;
}
#endif

esp_err_t waveshare_rgb_lcd_backlight_on(void)
{
    return ch422g_write_exio(0x1E);
}

esp_err_t waveshare_rgb_lcd_backlight_off(void)
{
    return ch422g_write_exio(0x1A);
}

esp_err_t waveshare_esp32_s3_rgb_panel_new(esp_lv_adapter_tear_avoid_mode_t tear_mode,
                                           esp_lv_adapter_rotation_t rotation,
                                           esp_lcd_panel_handle_t *panel_handle)
{
    if (panel_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *panel_handle = NULL;

    const uint8_t num_fbs = esp_lv_adapter_get_required_frame_buffer_count(tear_mode, rotation);

    ESP_LOGI(TAG, "Install RGB LCD panel driver (fbs=%u)", (unsigned)num_fbs);
    esp_lcd_rgb_panel_config_t panel_config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings =  {
            .pclk_hz = EXAMPLE_LCD_PIXEL_CLOCK_HZ,
            .h_res = EXAMPLE_LCD_H_RES,
            .v_res = EXAMPLE_LCD_V_RES,
            .hsync_pulse_width = 4,
            .hsync_back_porch = 8,
            .hsync_front_porch = 8,
            .vsync_pulse_width = 4,
            .vsync_back_porch = 8,
            .vsync_front_porch = 8,
            .flags = {
                .pclk_active_neg = 1,
            },
        },
        .data_width = EXAMPLE_RGB_DATA_WIDTH,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = num_fbs,
        .bounce_buffer_size_px = EXAMPLE_RGB_BOUNCE_BUFFER_SIZE,
        .dma_burst_size = 64,
        .hsync_gpio_num = EXAMPLE_LCD_IO_RGB_HSYNC,
        .vsync_gpio_num = EXAMPLE_LCD_IO_RGB_VSYNC,
        .de_gpio_num = EXAMPLE_LCD_IO_RGB_DE,
        .pclk_gpio_num = EXAMPLE_LCD_IO_RGB_PCLK,
        .disp_gpio_num = EXAMPLE_LCD_IO_RGB_DISP,
        .data_gpio_nums = {
            EXAMPLE_LCD_IO_RGB_DATA0,
            EXAMPLE_LCD_IO_RGB_DATA1,
            EXAMPLE_LCD_IO_RGB_DATA2,
            EXAMPLE_LCD_IO_RGB_DATA3,
            EXAMPLE_LCD_IO_RGB_DATA4,
            EXAMPLE_LCD_IO_RGB_DATA5,
            EXAMPLE_LCD_IO_RGB_DATA6,
            EXAMPLE_LCD_IO_RGB_DATA7,
            EXAMPLE_LCD_IO_RGB_DATA8,
            EXAMPLE_LCD_IO_RGB_DATA9,
            EXAMPLE_LCD_IO_RGB_DATA10,
            EXAMPLE_LCD_IO_RGB_DATA11,
            EXAMPLE_LCD_IO_RGB_DATA12,
            EXAMPLE_LCD_IO_RGB_DATA13,
            EXAMPLE_LCD_IO_RGB_DATA14,
            EXAMPLE_LCD_IO_RGB_DATA15,
        },
        .flags = {
            .fb_in_psram = 1,
        },
    };

    esp_err_t err = rgb_keep_framebuffers(num_fbs);
    if (err != ESP_OK) {
        return err;
    }
    for (uint8_t i = 0; i < num_fbs; i++) {
        panel_config.user_fbs[i] = s_keep_fb[i];
    }

    err = esp_lcd_new_rgb_panel(&panel_config, panel_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_rgb_panel failed: %s", esp_err_to_name(err));
        *panel_handle = NULL;
        return err;
    }
    ESP_LOGI(TAG, "Initialize RGB LCD panel");
    err = esp_lcd_panel_init(*panel_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_init failed: %s", esp_err_to_name(err));
        (void)esp_lcd_panel_del(*panel_handle);
        *panel_handle = NULL;
        return err;
    }
    return ESP_OK;
}

esp_err_t waveshare_esp32_s3_rgb_lcd_init(esp_lv_adapter_tear_avoid_mode_t tear_mode,
                                          esp_lv_adapter_rotation_t rotation,
                                          esp_lcd_panel_handle_t *panel_handle,
                                          esp_lcd_touch_handle_t *touch_handle)
{
    if ((panel_handle == NULL) || (touch_handle == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    *panel_handle = NULL;
    *touch_handle = NULL;

    ESP_ERROR_CHECK(waveshare_esp32_s3_rgb_panel_new(tear_mode, rotation, panel_handle));

#if CONFIG_EXAMPLE_LCD_TOUCH_CONTROLLER_GT911
    ESP_ERROR_CHECK(i2c_master_init_if_needed());
    ESP_ERROR_CHECK(waveshare_esp32_s3_touch_reset());

    esp_lcd_panel_io_handle_t tp_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    tp_io_config.scl_speed_hz = I2C_MASTER_FREQ_HZ;
    ESP_LOGI(TAG, "Initialize I2C panel IO");
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(s_i2c_bus, &tp_io_config, &tp_io_handle));

    ESP_LOGI(TAG, "Initialize touch controller GT911");
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = EXAMPLE_LCD_H_RES,
        .y_max = EXAMPLE_LCD_V_RES,
        .rst_gpio_num = EXAMPLE_PIN_NUM_TOUCH_RST,
        .int_gpio_num = EXAMPLE_PIN_NUM_TOUCH_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_gt911(tp_io_handle, &tp_cfg, touch_handle));
#endif

    return ESP_OK;
}