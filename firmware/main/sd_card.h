#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/**
 * Initialize SD card (SPI mode)
 * @return ESP_OK on success
 */
esp_err_t sd_card_init(void);

/**
 * Check if SD card is available and mounted
 * @return true if mounted
 */
bool sd_card_is_mounted(void);

/**
 * Get free space on SD card in bytes
 * @return free space or 0 if unavailable
 */
size_t sd_card_get_free_space(void);

/**
 * Unmount and deinitialize SD card
 */
void sd_card_deinit(void);
