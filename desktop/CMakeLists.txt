cmake_minimum_required(VERSION 3.20)
project(daylight_desktop LANGUAGES C CXX)

set(LVGL_DIR "${CMAKE_CURRENT_LIST_DIR}/../managed_components/lvgl__lvgl" CACHE PATH "LVGL 9.4 source directory")
if(NOT EXISTS "${LVGL_DIR}/lvgl.h")
    message(FATAL_ERROR "Build the device target first or provide -DLVGL_DIR=/path/to/lvgl-9.4.0")
endif()

set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_LIST_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
add_subdirectory("${LVGL_DIR}" lvgl EXCLUDE_FROM_ALL)
find_package(SDL2 CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WEBP REQUIRED IMPORTED_TARGET libwebp)

add_executable(daylight-sim simulator.cpp ../main/ui.c ../main/kit.c ../main/settings.c ../main/worker.c ../main/crashlog.c ../main/toast.c ../main/events.c ../main/header.c ../main/apps.c ../main/model.c ../main/pixel_font.c
    ../main/app_icons.c ../main/home_launcher.c ../main/home_scene.c ../main/app_list.c ../main/touch_input.c ../main/library.c
    ../main/files_app.c ../main/files_store.c ../main/file_tools.c
    ../main/file_tools_data.c ../main/file_tools_ui.c ../main/keyboard.c ../main/lock.c ../main/netupdate.c ../main/update.c ../main/cat.c ../main/cat_art.c ../main/lang.c ../main/lang_ru.c ../main/cat_voice.c ../main/cat_sounds.c ../main/status_icons.c ../main/organizer.c ../main/organizer_data.c
    ../main/programs.c ../main/calculators.c ../main/calculator_page.c ../main/instruments.c
    ../main/instruments_audio.c ../main/instruments_media.c ../main/instruments_image.c
    ../main/wifi_app.c ../main/wifi_service.c ../main/ble_app.c ../main/ble_service.c ../main/network_tools.c ../main/network_tools_io.c
    ../main/network_tools_transfer.c ../main/network_tools_check.c ../main/network_tools_ui.c
    ../main/browser.c ../main/browser_net.c ../main/browser_page.c ../main/browser_store.c
    ../main/browser_image.c ../main/browser_search.c ../main/browser_viewer.c guest_adapter.c
    ../main/voice_shortcut.c ../main/voice_shortcut_app.c ../main/voice_shortcut_capture.c
    ../main/voice_shortcut_profiles.c ../main/bezel.c voice_prompt.c)
find_package(Threads REQUIRED)
target_link_libraries(daylight-sim PRIVATE Threads::Threads)
if(APPLE)
    # Hashing and signature checks come with the system.
    target_link_libraries(daylight-sim PRIVATE "-framework Security" "-framework CoreFoundation")
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(daylight-sim PRIVATE OpenSSL::Crypto)
endif()
target_compile_features(daylight-sim PRIVATE cxx_std_17)
target_include_directories(daylight-sim PRIVATE ../main)
target_link_libraries(daylight-sim PRIVATE lvgl::lvgl SDL2::SDL2 PNG::PNG PkgConfig::WEBP)

option(DAYLIGHT_EMODOT "Exercise EMO-Dot controls and render round previews" OFF)
target_sources(daylight-sim PRIVATE
        ../main/fidget_strings.c ../main/fidget_planet.c
        ../main/fidget_zip.c ../main/fidget_ball.c
        ../main/fidget_wrap.c ../main/fidget_maze.c
        ../main/fidget_spin.c ../main/fidget_cradle.c ../main/fidget_pool.c
        ../main/fidget_glass.c ../main/fidget_spark.c ../main/fidget_flip.c ../main/fidget_hatch.c
        ../main/fidget_sound.c ../main/fidget_motion.c
        ../main/arcade.c ../main/arcade_draw.c
        ../main/visit_scene.c ../main/visit_link.c ../main/visits.c
        ../main/versus.c ../main/versus_net.c ../main/cat_look.c
        ../main/arcade_bubbles.c ../main/arcade_face.c
        ../main/arcade_bounce.c ../main/arcade_magnet.c
        ../main/arcade_cats.c ../main/arcade_logic.c ../main/arcade_smart.c)
if(DAYLIGHT_EMODOT)
    target_include_directories(daylight-sim PRIVATE ../boards/emodot)
    target_sources(daylight-sim PRIVATE ../boards/emodot/round.c)
    target_compile_definitions(daylight-sim PRIVATE CONFIG_DAYLIGHT_EMODOT=1)
endif()
