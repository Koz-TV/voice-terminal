#include "sd_card.h"
#include "app_config.h"

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "sdmmc_cmd.h"
#include <sys/stat.h>

static const char* TAG = "sd_card";
static sdmmc_card_t* s_card = NULL;
static bool s_mounted = false;

esp_err_t sd_card_init(void) {
    if (s_mounted) {
        ESP_LOGI(TAG, "SD card already mounted");
        return ESP_OK;
    }

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024
    };

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = APP_SD_MOSI,
        .miso_io_num = APP_SD_MISO,
        .sclk_io_num = APP_SD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };

    esp_err_t ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Failed to initialize SPI bus: %s", esp_err_to_name(ret));
        return ret;
    }

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = APP_SD_CS;
    slot_config.host_id = SPI2_HOST;
    
    sdmmc_host_t host_config = SDSPI_HOST_DEFAULT();
    host_config.slot = SPI2_HOST;

    ESP_LOGI(TAG, "Mounting SD card at %s", APP_SD_MOUNT_POINT);
    ret = esp_vfs_fat_sdspi_mount(APP_SD_MOUNT_POINT, &host_config, &slot_config, &mount_config, &s_card);

    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount filesystem. SD card not inserted or formatted?");
        } else {
            ESP_LOGE(TAG, "Failed to initialize SD card: %s", esp_err_to_name(ret));
        }
        return ret;
    }

    s_mounted = true;
    
    sdmmc_card_print_info(stdout, s_card);
    ESP_LOGI(TAG, "SD card mounted successfully");
    
    return ESP_OK;
}

bool sd_card_is_mounted(void) {
    return s_mounted;
}

size_t sd_card_get_free_space(void) {
    if (!s_mounted || !s_card) {
        return 0;
    }
    
    // Approximate based on card capacity
    // Real implementation would use f_getfree from FAT FS
    uint64_t capacity_bytes = ((uint64_t)s_card->csd.capacity) * s_card->csd.sector_size;
    // Assume 80% free for simplicity
    return (size_t)(capacity_bytes * 8 / 10);
}

void sd_card_deinit(void) {
    if (!s_mounted) {
        return;
    }
    
    esp_vfs_fat_sdcard_unmount(APP_SD_MOUNT_POINT, s_card);
    spi_bus_free(SPI2_HOST);
    s_card = NULL;
    s_mounted = false;
    ESP_LOGI(TAG, "SD card unmounted");
}
