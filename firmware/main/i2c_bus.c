#include "i2c_bus.h"
#include "app_config.h"

#include "esp_log.h"
#include <stdbool.h>

typedef struct {
    uint8_t addr;
    i2c_master_dev_handle_t dev;
} i2c_dev_entry_t;

static const char* TAG = "i2c_bus";
static bool s_inited;
static i2c_master_bus_handle_t s_bus;
static i2c_dev_entry_t s_devices[4];
static size_t s_device_count;

static i2c_master_dev_handle_t i2c_bus_get_dev(uint8_t addr) {
    for (size_t i = 0; i < s_device_count; ++i) {
        if (s_devices[i].addr == addr) {
            return s_devices[i].dev;
        }
    }
    if (s_device_count >= (sizeof(s_devices) / sizeof(s_devices[0]))) {
        ESP_LOGE(TAG, "I2C device table full");
        return NULL;
    }
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = APP_I2C_FREQ_HZ,
    };
    i2c_master_dev_handle_t dev = NULL;
    esp_err_t err = i2c_master_bus_add_device(s_bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add i2c device failed: %s", esp_err_to_name(err));
        return NULL;
    }
    s_devices[s_device_count++] = (i2c_dev_entry_t){.addr = addr, .dev = dev};
    return dev;
}

esp_err_t i2c_bus_init(void) {
    if (s_inited) {
        return ESP_OK;
    }
    i2c_master_bus_config_t conf = {
        .i2c_port = APP_I2C_PORT,
        .sda_io_num = APP_I2C_SDA,
        .scl_io_num = APP_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags.enable_internal_pullup = 1,
    };
    esp_err_t err = i2c_new_master_bus(&conf, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        return err;
    }
    (void)i2c_master_bus_reset(s_bus);
    s_inited = true;
    return ESP_OK;
}

i2c_master_bus_handle_t i2c_bus_get_handle(void) {
    return s_bus;
}

esp_err_t i2c_bus_write_reg(uint8_t addr, uint8_t reg, uint8_t val) {
    uint8_t data[2] = {reg, val};
    i2c_master_dev_handle_t dev = i2c_bus_get_dev(addr);
    if (!dev) {
        return ESP_FAIL;
    }
    return i2c_master_transmit(dev, data, sizeof(data), 100);
}

esp_err_t i2c_bus_read_reg(uint8_t addr, uint8_t reg, uint8_t* out, size_t len) {
    if (!out || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    i2c_master_dev_handle_t dev = i2c_bus_get_dev(addr);
    if (!dev) {
        return ESP_FAIL;
    }
    return i2c_master_transmit_receive(dev, &reg, sizeof(reg), out, len, 100);
}
