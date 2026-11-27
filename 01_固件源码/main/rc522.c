/*
 * RC522 驱动实现（ESP-IDF 版）
 */

#include "rc522.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

static const char* TAG = "RC522";

// SPI 事务锁
static spi_device_handle_t s_spi = NULL;

static void cs_low(void)  { gpio_set_level(RC522_PIN_CS, 0); }
static void cs_high(void) { gpio_set_level(RC522_PIN_CS, 1); }

static uint8_t spi_transfer(uint8_t data) {
    uint8_t rx = 0;
    spi_transaction_t t = {
        .length = 8,
        .tx_buffer = &data,
        .rx_buffer = &rx,
    };
    spi_device_polling_transmit(s_spi, &t);
    return rx;
}

uint8_t rc522_read_reg(rc522_t* dev, uint8_t addr) {
    cs_low();
    esp_rom_delay_us(3);
    spi_transfer(((addr << 1) & 0x7E) | 0x80);
    uint8_t v = spi_transfer(0x00);
    cs_high();
    esp_rom_delay_us(3);
    return v;
}

void rc522_write_reg(rc522_t* dev, uint8_t addr, uint8_t val) {
    cs_low();
    esp_rom_delay_us(3);
    spi_transfer((addr << 1) & 0x7E);
    spi_transfer(val);
    cs_high();
    esp_rom_delay_us(3);
}

static void set_bit(rc522_t* dev, uint8_t addr, uint8_t mask) {
    rc522_write_reg(dev, addr, rc522_read_reg(dev, addr) | mask);
}

esp_err_t rc522_init(rc522_t* dev) {
    dev->ready = false;
    dev->version = 0;

    // CS 和 RST 引脚
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << RC522_PIN_CS) | (1ULL << RC522_PIN_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    gpio_set_level(RC522_PIN_CS, 1);
    gpio_set_level(RC522_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    // SPI 总线
    spi_bus_config_t bus = {
        .mosi_io_num = RC522_PIN_MOSI,
        .miso_io_num = RC522_PIN_MISO,
        .sclk_io_num = RC522_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 2048,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
        return err;
    }

    // SPI 设备（1MHz，模式0）
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 1000000,
        .mode = 0,
        .spics_io_num = -1,       // CS 手动控制
        .queue_size = 4,
    };
    err = spi_bus_add_device(SPI2_HOST, &devcfg, &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI add device failed: %s", esp_err_to_name(err));
        return err;
    }
    dev->spi = s_spi;

    // 硬复位
    gpio_set_level(RC522_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(RC522_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(60));

    // 软复位
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_SOFT_RESET);
    vTaskDelay(pdMS_TO_TICKS(60));

    // 读版本
    dev->version = rc522_read_reg(dev, RC522_REG_VERSION);
    ESP_LOGI(TAG, "VersionReg = 0x%02X", dev->version);

    if (dev->version == 0x00 || dev->version == 0xFF) {
        ESP_LOGE(TAG, "RC522 no response");
        return ESP_FAIL;
    }

    // 定时器配置（40kHz 内部时钟）
    rc522_write_reg(dev, RC522_REG_T_MODE, 0x8D);
    rc522_write_reg(dev, RC522_REG_T_PRESCALER, 0x3E);
    rc522_write_reg(dev, RC522_REG_T_RELOAD_L, 30);
    rc522_write_reg(dev, RC522_REG_T_RELOAD_H, 0);

    // 100% ASK 调制
    rc522_write_reg(dev, RC522_REG_TX_ASK, 0x40);

    // CRC 预设 0x6363
    rc522_write_reg(dev, RC522_REG_MODE, 0x3D);

    // 开天线
    uint8_t tx = rc522_read_reg(dev, RC522_REG_TX_CONTROL);
    if ((tx & 0x03) != 0x03) {
        set_bit(dev, RC522_REG_TX_CONTROL, 0x03);
    }

    // 最大接收增益
    uint8_t rf = rc522_read_reg(dev, RC522_REG_RF_CFG);
    rc522_write_reg(dev, RC522_REG_RF_CFG, (rf & 0x8F) | 0x70);

    ESP_LOGI(TAG, "OK (Tx=0x%02X RFCfg=0x%02X)",
             rc522_read_reg(dev, RC522_REG_TX_CONTROL),
             rc522_read_reg(dev, RC522_REG_RF_CFG));

    dev->ready = true;
    return ESP_OK;
}

// 等待命令完成
static bool wait_irq(rc522_t* dev, uint8_t want_mask, uint32_t timeout_ms) {
    uint32_t t0 = xTaskGetTickCount();
    while ((xTaskGetTickCount() - t0) < pdMS_TO_TICKS(timeout_ms)) {
        uint8_t irq = rc522_read_reg(dev, RC522_REG_COM_IRQ);
        if (irq & want_mask) return true;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return false;
}

// 完整读卡：REQA + Anticollision + Select
bool rc522_read_card(rc522_t* dev, uint8_t* uid) {
    if (!dev->ready) return false;

    // ---------- 1. REQA ----------
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_IDLE);
    rc522_write_reg(dev, RC522_REG_COM_IRQ, 0x7F);
    rc522_write_reg(dev, RC522_REG_FIFO_LEVEL, 0x80);      // flush
    rc522_write_reg(dev, RC522_REG_FIFO_DATA, 0x26);       // REQA
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_TRANSCEIVE);
    rc522_write_reg(dev, RC522_REG_BIT_FRAMING, 0x87);     // StartSend + 7bit

    if (!wait_irq(dev, 0x30, 50)) {
        rc522_write_reg(dev, RC522_REG_BIT_FRAMING, 0x00);
        return false;
    }
    rc522_write_reg(dev, RC522_REG_BIT_FRAMING, 0x00);

    if (rc522_read_reg(dev, RC522_REG_ERROR) & 0x13) return false;
    if (rc522_read_reg(dev, RC522_REG_FIFO_LEVEL) != 2) return false;

    // 读走 ATQA
    rc522_read_reg(dev, RC522_REG_FIFO_DATA);
    rc522_read_reg(dev, RC522_REG_FIFO_DATA);

    // ---------- 2. Anticollision ----------
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_IDLE);
    rc522_write_reg(dev, RC522_REG_COM_IRQ, 0x7F);
    rc522_write_reg(dev, RC522_REG_FIFO_LEVEL, 0x80);
    rc522_write_reg(dev, RC522_REG_FIFO_DATA, 0x93);       // SEL cascade 1
    rc522_write_reg(dev, RC522_REG_FIFO_DATA, 0x20);       // NVB = 0x20
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_TRANSCEIVE);
    rc522_write_reg(dev, RC522_REG_BIT_FRAMING, 0x80);     // StartSend

    if (!wait_irq(dev, 0x30, 50)) return false;
    if (rc522_read_reg(dev, RC522_REG_ERROR) & 0x13) return false;

    uint8_t n = rc522_read_reg(dev, RC522_REG_FIFO_LEVEL);
    if (n < 5) return false;

    for (int i = 0; i < 4; i++) {
        uid[i] = rc522_read_reg(dev, RC522_REG_FIFO_DATA);
    }

    // ---------- 3. HaltA ----------
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_IDLE);
    rc522_write_reg(dev, RC522_REG_COM_IRQ, 0x7F);
    rc522_write_reg(dev, RC522_REG_FIFO_LEVEL, 0x80);
    rc522_write_reg(dev, RC522_REG_FIFO_DATA, 0x50);       // HaltA
    rc522_write_reg(dev, RC522_REG_FIFO_DATA, 0x00);
    rc522_write_reg(dev, RC522_REG_COMMAND, RC522_CMD_TRANSCEIVE);
    rc522_write_reg(dev, RC522_REG_BIT_FRAMING, 0x80);
    wait_irq(dev, 0x30, 20);

    return true;
}
