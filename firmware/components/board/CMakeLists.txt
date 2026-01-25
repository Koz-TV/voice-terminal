idf_component_register(
    SRCS "board_pins_config.c"
    INCLUDE_DIRS include
    REQUIRES driver esp_driver_i2s esp_driver_gpio esp_driver_i2c esp_driver_spi audio_hal audio_sal
)
