file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/os_stage.h" stage_line REGEX "^#define DAYLIGHT_STAGE [1-4]$")
string(REGEX REPLACE ".* ([1-4])$" "\\1" stage "${stage_line}")
file(GLOB app_sources RELATIVE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/*.c")
set(extra_deps "")
if(stage LESS 2)
    list(FILTER app_sources EXCLUDE REGEX "^(wifi_|tls_clock)")
else()
    list(APPEND extra_deps esp_wifi esp_netif esp_event lwip)
endif()
if(stage LESS 3)
    list(FILTER app_sources EXCLUDE REGEX "^guest_")
else()
    list(APPEND extra_deps json pthread wasm-micro-runtime)
endif()
if(stage LESS 4)
    list(FILTER app_sources EXCLUDE REGEX "^(arcade|fidget|versus|visit|cat_look|home_launcher|instruments|programs|organizer|network_tools|workshop|reference|file_tools|calculator|time_tools|ble_|browser|voice_shortcut)")
else()
    list(APPEND extra_deps esp_jpeg esp_http_client esp_http_server bt)
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/emodot.h")
    list(APPEND extra_deps esp_lcd_st77916 esp_driver_ledc esp_driver_gpio esp_driver_i2s
                           esp_driver_sdmmc esp_adc)
else()
    list(APPEND extra_deps m5stack_core_s3 esp_lcd_ili9341)
endif()
idf_component_register(SRCS ${app_sources} INCLUDE_DIRS "."
    REQUIRES esp_lvgl_port lvgl esp_codec_dev nvs_flash esp_timer
             esp_driver_i2c esp_driver_pcnt fatfs wear_levelling esp_partition
             esp_driver_usb_serial_jtag mbedtls esp_lcd_touch esp_lcd esp_driver_spi
             esp_driver_sdspi sdmmc app_update esp_app_format ${extra_deps})
if(NOT stage LESS 4)
    include(browser_webp.cmake)
endif()
if(NOT stage LESS 2)
    # Validate the server address, UDP port, and echoed request timestamp.
    idf_component_get_property(lwip_target lwip COMPONENT_LIB)
    target_compile_definitions(${lwip_target} PRIVATE SNTP_CHECK_RESPONSE=2 SNTP_COMP_ROUNDTRIP=1)
endif()
if(CONFIG_COMPILER_OPTIMIZATION_SIZE)
    # Keep the display pipeline and time-sensitive per-frame/sample work at -O2.
    set_source_files_properties(board.c round.c arcade.c arcade_draw.c arcade_bubbles.c arcade_bounce.c arcade_face.c arcade_magnet.c cat.c cat_voice.c core_touch.c
        fidget_strings.c fidget_planet.c fidget_zip.c fidget_ball.c fidget_wrap.c fidget_maze.c fidget_sound.c
        home_scene.c memos.c pixel_font.c sd_card.c touch_input.c voice_shortcut.c
        PROPERTIES COMPILE_OPTIONS "-O2")
    foreach(component lvgl__lvgl esp_lcd esp_driver_spi esp_driver_i2s)
        idf_component_get_property(component_target ${component} COMPONENT_LIB)
        target_compile_options(${component_target} PRIVATE -O2)
    endforeach()
endif()
# The crash log listens on the two ways the system goes down (crashlog.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-Wl,--wrap=esp_system_abort")
