/*
 * SSD1306 OLED 驱动（ESP-IDF 版，7 针 SPI）
 * 自己实现，不依赖任何库
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_err.h"

// 引脚（nanoESP32-C6 V1.0）
#define OLED_PIN_CS   4
#define OLED_PIN_DC   5
#define OLED_PIN_RES  10

#define OLED_WIDTH    128
#define OLED_HEIGHT   64

typedef struct {
    spi_device_handle_t spi;
    bool ready;
} oled_t;

esp_err_t oled_init(oled_t* o);
void oled_clear(oled_t* o);
void oled_flush(oled_t* o);
void oled_text(oled_t* o, int x, int y, const char* s);
void oled_text_size(oled_t* o, int x, int y, const char* s, int scale);
void oled_hline(oled_t* o, int x, int y, int w);
void oled_rect(oled_t* o, int x, int y, int w, int h);
