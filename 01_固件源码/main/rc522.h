/*
 * RC522 驱动（ESP-IDF 版）
 * 自己实现，不依赖 MFRC522 库
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_err.h"

// 引脚定义（nanoESP32-C6 V1.0）
#define RC522_PIN_SCK    6
#define RC522_PIN_MOSI   7
#define RC522_PIN_MISO   2
#define RC522_PIN_CS     11
#define RC522_PIN_RST    12

// 寄存器
#define RC522_REG_COMMAND      0x01
#define RC522_REG_COM_I_EN     0x02
#define RC522_REG_DIV_I_EN     0x03
#define RC522_REG_COM_IRQ      0x04
#define RC522_REG_DIV_IRQ      0x05
#define RC522_REG_ERROR        0x06
#define RC522_REG_STATUS1      0x07
#define RC522_REG_STATUS2      0x08
#define RC522_REG_FIFO_DATA    0x09
#define RC522_REG_FIFO_LEVEL   0x0A
#define RC522_REG_CONTROL      0x0C
#define RC522_REG_BIT_FRAMING  0x0D
#define RC522_REG_COLL         0x0E
#define RC522_REG_MODE         0x11
#define RC522_REG_TX_CONTROL   0x14
#define RC522_REG_TX_ASK       0x15
#define RC522_REG_CRC_RESULT_H 0x21
#define RC522_REG_CRC_RESULT_L 0x22
#define RC522_REG_RF_CFG       0x26
#define RC522_REG_T_MODE       0x2A
#define RC522_REG_T_PRESCALER  0x2B
#define RC522_REG_T_RELOAD_H   0x2C
#define RC522_REG_T_RELOAD_L   0x2D
#define RC522_REG_VERSION      0x37

// 命令
#define RC522_CMD_IDLE         0x00
#define RC522_CMD_CALC_CRC     0x03
#define RC522_CMD_TRANSCEIVE   0x0C
#define RC522_CMD_SOFT_RESET   0x0F

typedef struct {
    spi_device_handle_t spi;
    bool ready;
    uint8_t version;
} rc522_t;

esp_err_t rc522_init(rc522_t* dev);
uint8_t rc522_read_reg(rc522_t* dev, uint8_t addr);
void rc522_write_reg(rc522_t* dev, uint8_t addr, uint8_t val);
bool rc522_read_card(rc522_t* dev, uint8_t* uid);
