#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"

esp_err_t i2c_bus_init(void);
i2c_master_bus_handle_t i2c_bus_get_handle(void);
esp_err_t i2c_bus_write_reg(uint8_t addr, uint8_t reg, uint8_t val);
esp_err_t i2c_bus_read_reg(uint8_t addr, uint8_t reg, uint8_t* out, size_t len);
