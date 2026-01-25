/**
 * Board configuration for M5Stack Cardputer Adv with ES8311 codec
 *
 * This file provides ESP-ADF compatible board definitions
 */

#ifndef _AUDIO_BOARD_H_
#define _AUDIO_BOARD_H_

#include "audio_hal.h"
#include "board_def.h"
#include "board_pins_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Audio board handle
 */
struct audio_board_handle {
    audio_hal_handle_t audio_hal;
    audio_hal_handle_t adc_hal;
};

typedef struct audio_board_handle *audio_board_handle_t;

/**
 * @brief Initialize audio board
 * @return The audio board handle
 */
audio_board_handle_t audio_board_init(void);

/**
 * @brief Initialize codec chip
 * @return The audio hal handle
 */
audio_hal_handle_t audio_board_codec_init(void);

/**
 * @brief Query audio_board_handle
 * @return The audio board handle
 */
audio_board_handle_t audio_board_get_handle(void);

/**
 * @brief Uninitialize the audio board
 * @param audio_board The handle of audio board
 * @return ESP_OK on success
 */
esp_err_t audio_board_deinit(audio_board_handle_t audio_board);

#ifdef __cplusplus
}
#endif

#endif /* _AUDIO_BOARD_H_ */
