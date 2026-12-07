file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/os_stage.h" stage_line REGEX "^#define DAYLIGHT_STAGE [1-4]$")
string(REGEX REPLACE ".* ([1-4])$" "\\1" stage "${stage_line}")
file(GLOB app_sources RELATIVE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/*.c")
set(extra_deps "")
if(stage LESS 2)
    list(FILTER app_sources EXCLUDE REGEX "^wifi_")
else()
    list(APPEND extra_deps esp_wifi esp_netif esp_event lwip)
endif()
if(stage LESS 3)
    list(FILTER app_sources EXCLUDE REGEX "^guest_")
else()
    list(APPEND extra_deps json pthread wasm-micro-runtime)
endif()
if(stage LESS 4)
    list(FILTER app_sources EXCLUDE REGEX "^(home_launcher|instruments|programs|organizer|network_tools|workshop|reference|file_tools|calculator|time_tools|ble_)")
else()
    list(APPEND extra_deps esp_jpeg esp_http_client esp_http_server bt)
endif()
idf_component_register(SRCS ${app_sources} INCLUDE_DIRS "."
    REQUIRES m5stack_core_s3 esp_lvgl_port lvgl esp_codec_dev nvs_flash esp_timer
             esp_driver_i2c esp_driver_pcnt fatfs wear_levelling esp_partition
             esp_driver_usb_serial_jtag mbedtls esp_lcd_touch esp_lcd esp_driver_spi
             esp_driver_sdspi sdmmc esp_lcd_ili9341 app_update esp_app_format ${extra_deps})
# The crash log listens on the two ways the system goes down (crashlog.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-Wl,--wrap=esp_system_abort")
