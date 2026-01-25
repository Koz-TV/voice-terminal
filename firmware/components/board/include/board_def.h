/**
 * Board definitions for M5Stack Cardputer Adv with ES8311 codec
 */

#ifndef _AUDIO_BOARD_DEFINITION_H_
#define _AUDIO_BOARD_DEFINITION_H_

#include "driver/gpio.h"

/**
 * @brief LED Function Definition (not used on Cardputer)
 */
#define GREEN_LED_GPIO              (-1)
#define BLUE_LED_GPIO               (-1)
#define RED_LED_GPIO                (-1)

/**
 * @brief SDCARD Function Definition
 */
#define FUNC_SDCARD_EN              (1)
#define SDCARD_OPEN_FILE_NUM_MAX    5
#define SDCARD_INTR_GPIO            (-1)
#define SDCARD_PWR_CTRL             (-1)

#define ESP_SD_PIN_CLK              GPIO_NUM_40
#define ESP_SD_PIN_CMD              GPIO_NUM_14
#define ESP_SD_PIN_D0               GPIO_NUM_39
#define ESP_SD_PIN_D1               (-1)
#define ESP_SD_PIN_D2               (-1)
#define ESP_SD_PIN_D3               (-1)
#define ESP_SD_PIN_D4               (-1)
#define ESP_SD_PIN_D5               (-1)
#define ESP_SD_PIN_D6               (-1)
#define ESP_SD_PIN_D7               (-1)
#define ESP_SD_PIN_CD               (-1)
#define ESP_SD_PIN_WP               (-1)

/**
 * @brief Audio Codec Chip Function Definition
 */
#define FUNC_AUDIO_CODEC_EN         (1)
#define CODEC_ADC_I2S_PORT          (0)
#define CODEC_ADC_BITS_PER_SAMPLE   (16)
#define CODEC_ADC_SAMPLE_RATE       (16000)
#define RECORD_HARDWARE_AEC         (false)
#define BOARD_PA_GAIN               (0)
#define HEADPHONE_DETECT            (-1)
#define PA_ENABLE_GPIO              (-1)
#define ES8311_MCLK_SOURCE          (0)  /* 0 From MCLK of esp32  1 From BCLK */

/**
 * @brief I2C pins for ES8311
 */
#define BOARD_I2C_PORT              I2C_NUM_0
#define BOARD_I2C_SDA               GPIO_NUM_8
#define BOARD_I2C_SCL               GPIO_NUM_9

/**
 * @brief Button Function Definition (handled by keyboard on Cardputer)
 */
#define FUNC_BUTTON_EN              (0)
#define INPUT_KEY_NUM               0
#define BUTTON_VOLUP_ID             (-1)
#define BUTTON_VOLDOWN_ID           (-1)
#define BUTTON_SET_ID               (-1)
#define BUTTON_PLAY_ID              (-1)
#define BUTTON_MODE_ID              (-1)
#define BUTTON_REC_ID               (-1)

/**
 * @brief Default audio codec config for ES8311
 */
#define AUDIO_CODEC_DEFAULT_CONFIG() {                   \
        .adc_input  = AUDIO_HAL_ADC_INPUT_LINE1,         \
        .dac_output = AUDIO_HAL_DAC_OUTPUT_ALL,          \
        .codec_mode = AUDIO_HAL_CODEC_MODE_BOTH,         \
        .i2s_iface = {                                   \
            .mode = AUDIO_HAL_MODE_SLAVE,                \
            .fmt = AUDIO_HAL_I2S_NORMAL,                 \
            .samples = AUDIO_HAL_16K_SAMPLES,            \
            .bits = AUDIO_HAL_BIT_LENGTH_16BITS,         \
        },                                               \
}

extern audio_hal_func_t AUDIO_CODEC_ES8311_DEFAULT_HANDLE;

#endif /* _AUDIO_BOARD_DEFINITION_H_ */
