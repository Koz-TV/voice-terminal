cmake_minimum_required(VERSION 3.16)

# Set ESP-ADF path to local submodule
set(ENV{ADF_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/esp-adf")

# Add ESP-ADF components to build
set(EXTRA_COMPONENT_DIRS ${EXTRA_COMPONENT_DIRS}
    $ENV{ADF_PATH}/components
    ${CMAKE_CURRENT_SOURCE_DIR}/components
)

# Exclude unused ESP-ADF components that have compatibility issues
set(EXCLUDE_COMPONENTS
    coredump_upload_service
    dueros_service
    clouds
    bluetooth_service
    battery_service
    wifi_service
    input_key_service
    display_service
    ota_service
    esp_actions
    esp_dispatcher
    tone_partition
    esp_peripherals
    audio_recorder
    audio_board
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(voice_terminal)
