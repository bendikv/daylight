# Google libwebp's portable decoder, without the encoder, tools, or threads.
# A pre-fetched archive may be unpacked at third_party/libwebp-1.6.0.
set(webp_source "${CMAKE_CURRENT_LIST_DIR}/../third_party/libwebp-1.6.0")
if(NOT EXISTS "${webp_source}/src/webp/decode.h")
    include(FetchContent)
    FetchContent_Declare(daylight_webp
        URL "https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz"
        URL_HASH SHA256=e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564)
    FetchContent_GetProperties(daylight_webp)
    if(NOT daylight_webp_POPULATED)
        FetchContent_Populate(daylight_webp)
    endif()
    set(webp_source "${daylight_webp_SOURCE_DIR}")
endif()
set(webp_sources
    dec/alpha_dec.c dec/buffer_dec.c dec/frame_dec.c dec/idec_dec.c
    dec/io_dec.c dec/quant_dec.c dec/tree_dec.c dec/vp8_dec.c
    dec/vp8l_dec.c dec/webp_dec.c
    dsp/alpha_processing.c dsp/cpu.c dsp/dec.c dsp/dec_clip_tables.c
    dsp/filters.c dsp/lossless.c dsp/rescaler.c dsp/upsampling.c dsp/yuv.c
    utils/bit_reader_utils.c utils/color_cache_utils.c utils/filters_utils.c
    utils/huffman_utils.c utils/palette.c utils/quant_levels_dec_utils.c
    utils/random_utils.c utils/rescaler_utils.c utils/thread_utils.c utils/utils.c)
list(TRANSFORM webp_sources PREPEND "${webp_source}/src/")
add_library(daylight_webp_decoder STATIC ${webp_sources})
target_include_directories(daylight_webp_decoder PRIVATE "${webp_source}" PUBLIC "${webp_source}/src")
target_compile_options(daylight_webp_decoder PRIVATE -Os -ffunction-sections -fdata-sections)
set_source_files_properties("${webp_source}/src/utils/utils.c" PROPERTIES
    COMPILE_DEFINITIONS "malloc=browser_webp_malloc;calloc=browser_webp_calloc")
target_link_libraries(${COMPONENT_LIB} PRIVATE daylight_webp_decoder)
