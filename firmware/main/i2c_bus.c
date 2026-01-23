#include "i2c_bus.h"
#include "app_config.h"

#include "esp_log.h"
#include <stdbool.h>

static const char* TAG = "i2c_bus";
static bool s_inited;

esp_err_t i2c_bus_init(void) {
    if (s_inited) {
        return ESP_OK;
    }
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = APP_I2C_SDA,
        .scl_io_num = APP_I2C_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = APP_I2C_FREQ_HZ,
    };
    esp_err_t err = i2c_param_config(APP_I2C_PORT, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_param_config failed: %s", esp_err_to_name(err));
        return err;
    }
    err = i2c_driver_install(APP_I2C_PORT, I2C_MODE_MASTER, 0, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "i2c_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }
    s_inited = true;
    return ESP_OK;
}

esp_err_t i2c_bus_write_reg(uint8_t addr, uint8_t reg, uint8_t val) {
    uint8_t data[2] = {reg, val};
    return i2c_master_write_to_device(APP_I2C_PORT, addr, data, sizeof(data), pdMS_TO_TICKS(100));
}

esp_err_t i2c_bus_read_reg(uint8_t addr, uint8_t reg, uint8_t* out, size_t len) {
    if (!out || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return i2c_master_write_read_device(APP_I2C_PORT, addr, &reg, sizeof(reg), out, len, pdMS_TO_TICKS(100));
}
