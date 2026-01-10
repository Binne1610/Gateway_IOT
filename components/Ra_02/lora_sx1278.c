#include "lora_sx1278.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <string.h>

#define REG_FIFO                    0x00
#define REG_OP_MODE                 0x01
#define REG_FRF_MSB                 0x06
#define REG_FRF_MID                 0x07
#define REG_FRF_LSB                 0x08
#define REG_PA_CONFIG               0x09
#define REG_LNA                     0x0C
#define REG_FIFO_ADDR_PTR           0x0D
#define REG_FIFO_TX_BASE_ADDR       0x0E
#define REG_FIFO_RX_BASE_ADDR       0x0F
#define REG_FIFO_RX_CURRENT_ADDR    0x10
#define REG_IRQ_FLAGS               0x12
#define REG_RX_NB_BYTES             0x13
#define REG_PKT_SNR_VALUE           0x19
#define REG_PKT_RSSI_VALUE          0x1A
#define REG_MODEM_CONFIG_1          0x1D
#define REG_MODEM_CONFIG_2          0x1E
#define REG_PREAMBLE_MSB            0x20
#define REG_PREAMBLE_LSB            0x21
#define REG_PAYLOAD_LENGTH          0x22
#define REG_MODEM_CONFIG_3          0x26
#define REG_RSSI_WIDEBAND           0x2C
#define REG_DETECTION_OPTIMIZE      0x31
#define REG_DETECTION_THRESHOLD     0x37
#define REG_SYNC_WORD               0x39
#define REG_DIO_MAPPING_1           0x40
#define REG_VERSION                 0x42

#define MODE_LONG_RANGE_MODE        0x80
#define MODE_SLEEP                  0x00
#define MODE_STDBY                  0x01
#define MODE_TX                     0x03
#define MODE_RX_CONTINUOUS          0x05
#define MODE_RX_SINGLE              0x06

#define IRQ_TX_DONE_MASK            0x08
#define IRQ_RX_DONE_MASK            0x40
#define IRQ_PAYLOAD_CRC_ERROR_MASK  0x20

static const char *TAG = "LoRa_RX";
static spi_device_handle_t spi_dev;

static void lora_write_reg(uint8_t reg, uint8_t value) {
    uint8_t tx_data[2] = {(uint8_t)(reg | 0x80), value};
    spi_transaction_t t = {};
    memset(&t, 0, sizeof(t));
    t.length = 16;
    t.tx_buffer = tx_data;
    spi_device_transmit(spi_dev, &t);
}

static uint8_t lora_read_reg(uint8_t reg) {
    uint8_t tx_data[2] = {(uint8_t)(reg & 0x7F), 0x00};
    uint8_t rx_data[2] = {0};
    spi_transaction_t t = {};
    memset(&t, 0, sizeof(t));
    t.length = 16;
    t.tx_buffer = tx_data;
    t.rx_buffer = rx_data;
    spi_device_transmit(spi_dev, &t);
    return rx_data[1];
}

static void lora_reset(void) {
    gpio_set_level(LORA_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(LORA_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static void lora_sleep(void) {
    lora_write_reg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_SLEEP);
}

static void lora_standby(void) {
    lora_write_reg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_STDBY);
}

static void lora_rx_continuous(void) {
    lora_write_reg(REG_OP_MODE, MODE_LONG_RANGE_MODE | MODE_RX_CONTINUOUS);
}

esp_err_t lora_init(void) {
    esp_err_t ret;
    gpio_config_t io_conf = {};
    memset(&io_conf, 0, sizeof(io_conf));
    io_conf.pin_bit_mask = (1ULL << LORA_RST);
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gpio_config(&io_conf);
    io_conf.pin_bit_mask = (1ULL << LORA_DIO0);
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&io_conf);
    spi_bus_config_t buscfg = {};
    memset(&buscfg, 0, sizeof(buscfg));
    buscfg.mosi_io_num = LORA_MOSI;
    buscfg.miso_io_num = LORA_MISO;
    buscfg.sclk_io_num = LORA_SCK;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = 4096;
    ret = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPI bus");
        return ret;
    }
    spi_device_interface_config_t devcfg = {};
    memset(&devcfg, 0, sizeof(devcfg));
    devcfg.clock_speed_hz = 8000000;
    devcfg.mode = 0;
    devcfg.spics_io_num = LORA_CS;
    devcfg.queue_size = 3;
    ret = spi_bus_add_device(SPI2_HOST, &devcfg, &spi_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add SPI device");
        return ret;
    }
    lora_reset();
    uint8_t version = lora_read_reg(REG_VERSION);
    ESP_LOGI(TAG, "LoRa SX1278 Version: 0x%02X", version);
    if (version != 0x12) {
        ESP_LOGE(TAG, "Unexpected LoRa version");
        return ESP_FAIL;
    }
    lora_sleep();
    vTaskDelay(pdMS_TO_TICKS(10));
    uint32_t frf = ((uint64_t)433175000 << 19) / 32000000;
    lora_write_reg(REG_FRF_MSB, (uint8_t)(frf >> 16));
    lora_write_reg(REG_FRF_MID, (uint8_t)(frf >> 8));
    lora_write_reg(REG_FRF_LSB, (uint8_t)(frf >> 0));
    lora_write_reg(REG_MODEM_CONFIG_1, 0x72);
    lora_write_reg(REG_MODEM_CONFIG_2, 0x94); // SF9 (0x94) thay vì SF7 (0x74) - ĐỒNG BỘ VỚI NODE
    lora_write_reg(REG_MODEM_CONFIG_3, 0x04);
    lora_write_reg(REG_PREAMBLE_MSB, 0x00);
    lora_write_reg(REG_PREAMBLE_LSB, 0x08);
    lora_write_reg(REG_SYNC_WORD, 0x34);
    lora_write_reg(REG_FIFO_RX_BASE_ADDR, 0x00);
    lora_write_reg(REG_LNA, 0x23);
    lora_standby();
    ESP_LOGI(TAG, "LoRa initialized successfully");
    ESP_LOGI(TAG, "Frequency: 433.175 MHz, BW: 125 kHz, SF: 9, CR: 4/5, Sync: 0x34");
    return ESP_OK;
}

int lora_receive(uint8_t *buffer, size_t size) {
    lora_write_reg(REG_IRQ_FLAGS, 0xFF);
    lora_rx_continuous();
    int timeout = 5000;
    while (timeout > 0) {
        uint8_t irq_flags = lora_read_reg(REG_IRQ_FLAGS);
        if (irq_flags & IRQ_RX_DONE_MASK) {
            if (irq_flags & IRQ_PAYLOAD_CRC_ERROR_MASK) {
                ESP_LOGW(TAG, "CRC Error");
                lora_write_reg(REG_IRQ_FLAGS, 0xFF);
                return -1;
            }
            uint8_t rx_nb_bytes = lora_read_reg(REG_RX_NB_BYTES);
            uint8_t rx_addr = lora_read_reg(REG_FIFO_RX_CURRENT_ADDR);
            lora_write_reg(REG_FIFO_ADDR_PTR, rx_addr);
            for (int i = 0; i < rx_nb_bytes && i < size; i++) {
                buffer[i] = lora_read_reg(REG_FIFO);
            }
            int16_t rssi = lora_read_reg(REG_PKT_RSSI_VALUE) - 164;
            int8_t snr = (int8_t)lora_read_reg(REG_PKT_SNR_VALUE) / 4;
            ESP_LOGI(TAG, "Packet received: %d bytes, RSSI: %d dBm, SNR: %d dB", rx_nb_bytes, rssi, snr);
            lora_write_reg(REG_IRQ_FLAGS, 0xFF);
            return rx_nb_bytes;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        timeout -= 10;
    }
    ESP_LOGW(TAG, "RX Timeout");
    return 0;
}
