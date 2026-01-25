/**
 * Board pin configuration for M5Stack Cardputer Adv with ES8311 codec
 */

#ifndef _BOARD_PINS_CONFIG_H_
#define _BOARD_PINS_CONFIG_H_

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// I2S TX (Speaker) GPIO Configuration
#define BOARD_I2S_TX_BCK        GPIO_NUM_41
#define BOARD_I2S_TX_WS         GPIO_NUM_43
#define BOARD_I2S_TX_DOUT       GPIO_NUM_42

// I2S RX (Microphone) GPIO Configuration
#define BOARD_I2S_RX_BCK        GPIO_NUM_41
#define BOARD_I2S_RX_WS         GPIO_NUM_43
#define BOARD_I2S_RX_DIN        GPIO_NUM_46

/**
 * Board I2S pin configuration structure.
 */
typedef struct {
    gpio_num_t mck_io_num;
    gpio_num_t bck_io_num;
    gpio_num_t ws_io_num;
    gpio_num_t data_out_num;
    gpio_num_t data_in_num;
} board_i2s_pin_t;

/**
 * Get I2C pin configuration
 */
esp_err_t get_i2c_pins(i2c_port_t port, i2c_config_t *i2c_config);

/**
 * Get I2S pin configuration for a specific port
 */
esp_err_t get_i2s_pins(int port, board_i2s_pin_t *i2s_config);

/**
 * Get SPI pin configuration (not used, but required by ESP-ADF)
 */
esp_err_t get_spi_pins(spi_bus_config_t *spi_config, spi_device_interface_config_t *spi_device_config);

/**
 * Get SD card interrupt GPIO
 */
int8_t get_sdcard_intr_gpio(void);

/**
 * Get max open files for SD card
 */
int8_t get_sdcard_open_file_num_max(void);

/**
 * Get SD card power control GPIO
 */
int8_t get_sdcard_power_ctrl_gpio(void);

/**
 * Get headphone detect GPIO
 */
int8_t get_headphone_detect_gpio(void);

/**
 * Get PA enable GPIO
 */
int8_t get_pa_enable_gpio(void);

/**
 * Get button IDs (not used on Cardputer)
 */
int8_t get_input_rec_id(void);
int8_t get_input_mode_id(void);
int8_t get_input_set_id(void);
int8_t get_input_play_id(void);
int8_t get_input_volup_id(void);
int8_t get_input_voldown_id(void);

/**
 * Get LED GPIOs
 */
int8_t get_green_led_gpio(void);
int8_t get_blue_led_gpio(void);

/**
 * Get ES8311 MCLK source
 */
int8_t get_es8311_mclk_src(void);

/**
 * Get ES7243 MCLK GPIO (not used on Cardputer)
 */
int8_t get_es7243_mclk_gpio(void);

/**
 * Get reset board GPIO (not used on Cardputer)
 */
int8_t get_reset_board_gpio(void);

#ifdef __cplusplus
}
#endif

#endif /* _BOARD_PINS_CONFIG_H_ */
