#include "browser_image.h"
#include "browser_net.h"
#include "kit.h"
#include "src/libs/lodepng/lodepng.h"

#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "jpeg_decoder.h"
#else
#include "src/libs/tjpgd/tjpgd.h"
#endif

enum {
    IMAGE_BYTES = WEB_MAX_BODY,
    MAX_JPEG_SIDE = 2048, MAX_JPEG_PIXELS = 2048 * 1024,
    MAX_PNG_SIDE = 1536, MAX_PNG_PIXELS = 768 * 1024,
    MAX_WEBP_SIDE = 3072, MAX_WEBP_PIXELS = 2 * 1024 * 1024,
    MAX_WEBP_LOSSLESS_PIXELS = 768 * 1024,
    THUMB_WIDTH = 320, THUMB_HEIGHT = 240
};

typedef struct {
    uint8_t *data;
    size_t used, capacity;
    bool (*cancelled)(void *);
    void *context;
} download_t;

static void *external(void *allocation, size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(allocation, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(allocation, bytes);
#endif
}

static bool download_cancelled(void *context)
{
    download_t *download = context;
    return download->cancelled && download->cancelled(download->context);
}

static bool download_begin(void *context, size_t bytes)
{
    download_t *download = context;
    if (bytes > IMAGE_BYTES) return false;
    download->capacity = bytes ? bytes : 4096;
    download->data = external(NULL, download->capacity);
    return download->data != NULL;
}

static bool download_chunk(void *context, const char *bytes, size_t size)
{
    download_t *download = context;
    if (!download->data || size > IMAGE_BYTES - download->used || download_cancelled(context)) return false;
    size_t required = download->used + size;
    if (required > download->capacity) {
        size_t capacity = download->capacity * 2;
        if (capacity < required) capacity = required;
        if (capacity > IMAGE_BYTES) capacity = IMAGE_BYTES;
        uint8_t *data = external(download->data, capacity);
        if (!data) return false;
        download->data = data;
        download->capacity = capacity;
    }
    memcpy(download->data + download->used, bytes, size);
    download->used = required;
    return true;
}

void browser_image_free(browser_image_t *image)
{
    free(image->pixels);
    *image = (browser_image_t){0};
}

static uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
    return (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

static bool downsample_rgba(download_t *download, const uint8_t *pixels, size_t stride,
                            unsigned width, unsigned height, browser_image_t *out)
{
    const unsigned r = (KIT_PANEL >> 16) & 255, g = (KIT_PANEL >> 8) & 255, b = KIT_PANEL & 255;
    for (unsigned y = 0; y < out->height; ++y) {
        if (download_cancelled(download)) return false;
        const uint8_t *row = pixels + (size_t)(y * height / out->height) * stride;
        for (unsigned x = 0; x < out->width; ++x) {
            const uint8_t *p = row + 4u * (x * width / out->width);
            unsigned alpha = p[3], background = 255 - alpha;
            out->pixels[y * out->width + x] = rgb565((alpha * p[0] + background * r) / 255,
                                                     (alpha * p[1] + background * g) / 255,
                                                     (alpha * p[2] + background * b) / 255);
        }
    }
    return true;
}

static bool output_fits(unsigned max_width, unsigned max_height)
{
    return max_width && max_height && max_width <= BROWSER_IMAGE_DETAIL_WIDTH && max_height <= BROWSER_IMAGE_DETAIL_HEIGHT;
}

static void fit_size(unsigned *width, unsigned *height, unsigned max_width, unsigned max_height)
{
    if (*width > max_width || *height > max_height) {
        if (*width * max_height >= *height * max_width) {
            *height = *height * max_width / *width;
            *width = max_width;
        } else {
            *width = *width * max_height / *height;
            *height = max_height;
        }
        if (!*width) *width = 1;
        if (!*height) *height = 1;
    }
}

static bool new_image(unsigned width, unsigned height, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    fit_size(&width, &height, max_width, max_height);
    uint16_t *pixels = external(NULL, (size_t)width * height * sizeof(*pixels));
    if (!pixels) return false;
    *out = (browser_image_t){(uint16_t)width, (uint16_t)height, pixels};
    return true;
}

bool browser_image_thumbnail(const browser_image_t *source, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    *out = (browser_image_t){0};
    if (!source->pixels || !source->width || !source->height || !output_fits(max_width, max_height) ||
        !new_image(source->width, source->height, max_width, max_height, out)) return false;
    if (out->width == source->width && out->height == source->height) {
        memcpy(out->pixels, source->pixels, (size_t)out->width * out->height * sizeof(*out->pixels));
        return true;
    }
    for (unsigned y = 0; y < out->height; ++y) {
        const uint16_t *row = source->pixels + (size_t)(y * source->height / out->height) * source->width;
        for (unsigned x = 0; x < out->width; ++x)
            out->pixels[(size_t)y * out->width + x] = row[x * source->width / out->width];
    }
    return true;
}

static uint32_t be32(const uint8_t *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static bool png_dimensions(const download_t *download, unsigned *width, unsigned *height)
{
    static const uint8_t signature[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    const uint8_t *in = download->data;
    if (download->used < 33 || memcmp(in, signature, sizeof(signature))) return false;
    uint32_t w = be32(in + 16), h = be32(in + 20);
    /* LVGL's PNG buffer has four bytes per pixel. A 16-bit source can
       require eight decoded bytes per pixel before color conversion. */
    if (!w || !h || w > MAX_PNG_SIDE || h > MAX_PNG_SIDE || w * h > MAX_PNG_PIXELS || in[24] > 8)
        return false;
    *width = w;
    *height = h;
    return true;
}

static bool decode_png(download_t *download, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    unsigned width, height;
    if (!png_dimensions(download, &width, &height)) return false;
    LodePNGState decoder;
    lodepng_state_init(&decoder);
    decoder.info_raw.colortype = LCT_RGBA;
    decoder.info_raw.bitdepth = 8;
    /* Allow interlace passes, but stop inflated data near the upper bound
       implied by the header. Metadata is irrelevant to inline reading. */
    decoder.decoder.zlibsettings.max_output_size = (size_t)(width * 4 + 8) * height + 32;
#ifdef LODEPNG_COMPILE_ANCILLARY_CHUNKS
    decoder.decoder.read_text_chunks = 0;
    decoder.decoder.max_icc_size = 32768;
#endif
    unsigned char *raw = NULL;
    unsigned decoded_width = 0, decoded_height = 0;
    unsigned error = lodepng_decode(&raw, &decoded_width, &decoded_height, &decoder, download->data, download->used);
    lodepng_state_cleanup(&decoder);
    /* LVGL's bundled LodePNG returns its draw buffer, rather than only the pixels. */
    lv_draw_buf_t *decoded = (lv_draw_buf_t *)raw;
    bool ok = !error && decoded && decoded_width == width && decoded_height == height &&
              !download_cancelled(download) && new_image(width, height, max_width, max_height, out);
    if (ok) ok = downsample_rgba(download, decoded->data, decoded->header.stride, width, height, out);
    if (decoded) lv_draw_buf_destroy(decoded);
    return ok;
}

#ifdef ESP_PLATFORM
/* libwebp's private allocator is redirected here, so it cannot consume the
   internal heap shared by touch, Wi-Fi and other real-time work. */
void *browser_webp_malloc(size_t bytes)
{
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void *browser_webp_calloc(size_t count, size_t size)
{
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#endif

static bool decode_webp_detail(download_t *download, WebPDecoderConfig *config)
{
    WebPIDecoder *decoder = WebPIDecode(NULL, 0, config);
    if (!decoder) return false;
    VP8StatusCode status = VP8_STATUS_SUSPENDED;
    for (size_t length = 0; length < download->used && status == VP8_STATUS_SUSPENDED;) {
        if (download_cancelled(download)) break;
        length += 8192;
        if (length > download->used) length = download->used;
        /* WebPIUpdate reuses the original download, with no second copy of
           the compressed input. Each step gives cancellation a chance. */
        status = WebPIUpdate(decoder, download->data, length);
    }
    WebPIDelete(decoder);
    return status == VP8_STATUS_OK;
}

static bool decode_webp(download_t *download, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config) ||
        WebPGetFeatures(download->data, download->used, &config.input) != VP8_STATUS_OK ||
        config.input.has_animation || config.input.width <= 0 || config.input.height <= 0 ||
        config.input.width > MAX_WEBP_SIDE || config.input.height > MAX_WEBP_SIDE)
        return false;
    unsigned width = (unsigned)config.input.width, height = (unsigned)config.input.height;
    unsigned limit = config.input.format == 1 && !config.input.has_alpha ? MAX_WEBP_PIXELS : MAX_WEBP_LOSSLESS_PIXELS;
    if (width * height > limit || download_cancelled(download)) return false;
    unsigned w = width, h = height;
    fit_size(&w, &h, max_width, max_height);
    /* Opaque images decode directly into their two-byte display buffer.
       Keep RGBA only when compositing is needed, then pack it in place. */
    bool detail = w > THUMB_WIDTH || h > THUMB_HEIGHT;
    bool alpha = config.input.has_alpha;
    const unsigned stride = w * (alpha ? 4u : 2u);
    const size_t bytes = (size_t)stride * h;
    uint8_t *pixels = external(NULL, bytes);
    if (!pixels) return false;
    config.output.colorspace = alpha ? MODE_RGBA : MODE_RGB_565;
    config.output.is_external_memory = 1;
    config.output.u.RGBA = (WebPRGBABuffer){.rgba = pixels, .stride = (int)stride, .size = bytes};
    config.options.use_scaling = width != w || height != h;
    config.options.scaled_width = w;
    config.options.scaled_height = h;
    bool decoded = detail ? decode_webp_detail(download, &config) :
                   WebPDecode(download->data, download->used, &config) == VP8_STATUS_OK;
    bool ok = decoded && config.output.width == (int)w && config.output.height == (int)h && !download_cancelled(download);
    WebPFreeDecBuffer(&config.output);
    if (!ok) {
        free(pixels);
        return false;
    }
    *out = (browser_image_t){(uint16_t)w, (uint16_t)h, (uint16_t *)pixels};
    if (alpha) {
        if (!downsample_rgba(download, pixels, stride, w, h, out)) return false;
        uint16_t *tight = external(pixels, (size_t)w * h * sizeof(*out->pixels));
        if (tight) out->pixels = tight;
        return true;
    }
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
    /* The pinned decoder emits the high byte first. The bitmap uses native order. */
    for (unsigned y = 0; y < h; ++y) {
        if (download_cancelled(download)) return false;
        for (unsigned x = 0; x < w; ++x) {
            size_t i = (size_t)y * w + x;
            out->pixels[i] = (uint16_t)(pixels[2 * i] << 8 | pixels[2 * i + 1]);
        }
    }
#endif
    return true;
}

static bool jpeg_dimensions(const download_t *download, unsigned *width, unsigned *height)
{
    const uint8_t *data = download->data;
    const size_t length = download->used;
    if (length < 8 || data[0] != 0xff || data[1] != 0xd8 ||
        data[length - 2] != 0xff || data[length - 1] != 0xd9) return false;
    unsigned components = 0;
    for (size_t i = 2; length - i >= 4;) {
        if (data[i++] != 0xff) return false;
        while (i < length && data[i] == 0xff) ++i;
        if (length - i < 3) return false;
        unsigned marker = data[i++], bytes = ((unsigned)data[i] << 8) | data[i + 1];
        if (bytes < 2 || bytes > length - i) return false;
        if (marker == 0xc0) {
            if (bytes < 11 || components || data[i + 2] != 8) return false;
            *height = ((unsigned)data[i + 3] << 8) | data[i + 4];
            *width = ((unsigned)data[i + 5] << 8) | data[i + 6];
            components = data[i + 7];
            if ((components != 1 && components != 3) || bytes != 8 + 3 * components) return false;
            if (!*width || !*height || *width > MAX_JPEG_SIDE || *height > MAX_JPEG_SIDE ||
                *width * *height > MAX_JPEG_PIXELS) return false;
        } else if (marker == 0xda) {
            return components && bytes >= 6 + 2 * components && length - i - bytes > 2;
        } else if ((marker >= 0xc1 && marker <= 0xcf && marker != 0xc4) || marker == 0xd9) {
            return false; /* Progressive and other non-baseline frames. */
        }
        i += bytes;
    }
    return false;
}

#ifdef ESP_PLATFORM
static void shrink_rgb565(uint16_t *pixels, unsigned width, unsigned height, unsigned scaled_width, unsigned scaled_height)
{
    /* Each output index is at or before its sample. Earlier writes cannot
       destroy later samples when the source and destination are shared. */
    for (unsigned y = 0; y < scaled_height; ++y) {
        const uint16_t *row = pixels + (size_t)(y * height / scaled_height) * width;
        for (unsigned x = 0; x < scaled_width; ++x)
            pixels[(size_t)y * scaled_width + x] = row[x * width / scaled_width];
    }
}

static bool decode_jpeg(download_t *download, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    unsigned width, height;
    if (!jpeg_dimensions(download, &width, &height)) return false;
    unsigned out_width = width, out_height = height;
    fit_size(&out_width, &out_height, max_width, max_height);
    unsigned scale = 0;
    while (scale < JPEG_IMAGE_SCALE_1_8 &&
           (width >> (scale + 1)) >= out_width && (height >> (scale + 1)) >= out_height)
        ++scale;
    const unsigned w = width >> scale, h = height >> scale;
    const size_t bytes = (size_t)w * h * sizeof(uint16_t);
    uint16_t *pixels = external(NULL, bytes);
    void *work = external(NULL, 4096);
    esp_jpeg_image_cfg_t config = {.indata = download->data, .indata_size = download->used,
                                   .outbuf = (uint8_t *)pixels, .outbuf_size = bytes,
                                   .out_format = JPEG_IMAGE_FORMAT_RGB565, .out_scale = (esp_jpeg_image_scale_t)scale,
                                   .advanced = {.working_buffer = work, .working_buffer_size = 4096}};
    esp_jpeg_image_output_t decoded = {0};
    bool ok = pixels && work && !download_cancelled(download) && esp_jpeg_decode(&config, &decoded) == ESP_OK &&
              decoded.width == w && decoded.height == h && decoded.output_len == bytes && !download_cancelled(download);
    if (ok) {
        *out = (browser_image_t){(uint16_t)out_width, (uint16_t)out_height, pixels};
        if (w != out_width || h != out_height) {
            shrink_rgb565(pixels, w, h, out_width, out_height);
            uint16_t *tight = external(pixels, (size_t)out_width * out_height * sizeof(uint16_t));
            if (tight) out->pixels = tight;
        }
    } else free(pixels);
    free(work);
    return ok;
}
#else
typedef struct { download_t *download; size_t offset; browser_image_t *out; } simulation_jpeg_t;

static size_t jpeg_read(JDEC *decoder, uint8_t *out, size_t length)
{
    simulation_jpeg_t *sim = decoder->device;
    if (download_cancelled(sim->download)) return 0;
    size_t remain = sim->download->used - sim->offset;
    if (length > remain) length = remain;
    if (out) memcpy(out, sim->download->data + sim->offset, length);
    sim->offset += length;
    return length;
}

static unsigned scale_up(unsigned at, unsigned from, unsigned to)
{
    return (at * to + from - 1) / from;
}

static int jpeg_tile(JDEC *decoder, void *rgb, JRECT *tile)
{
    simulation_jpeg_t *sim = decoder->device;
    if (download_cancelled(sim->download)) return 0;
    browser_image_t *out = sim->out;
    unsigned x0 = scale_up(tile->left, decoder->width, out->width);
    unsigned x1 = scale_up(tile->right + 1, decoder->width, out->width);
    unsigned y0 = scale_up(tile->top, decoder->height, out->height);
    unsigned y1 = scale_up(tile->bottom + 1, decoder->height, out->height);
    unsigned stride = (tile->right + 1u - tile->left) * 3;
    for (unsigned y = y0; y < y1; ++y) {
        const uint8_t *row = (const uint8_t *)rgb + (y * decoder->height / out->height - tile->top) * stride;
        for (unsigned x = x0; x < x1; ++x) {
            const uint8_t *p = row + (x * decoder->width / out->width - tile->left) * 3;
            out->pixels[y * out->width + x] = rgb565(p[0], p[1], p[2]);
        }
    }
    return 1;
}

static bool decode_jpeg(download_t *download, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    unsigned width, height;
    if (!jpeg_dimensions(download, &width, &height) || !new_image(width, height, max_width, max_height, out))
        return false;
    void *work = external(NULL, 6144);
    JDEC decoder;
    simulation_jpeg_t sim = {.download = download, .out = out};
    bool ok = work && jd_prepare(&decoder, jpeg_read, work, 6144, &sim) == JDR_OK &&
              decoder.width == width && decoder.height == height &&
              jd_decomp(&decoder, jpeg_tile, 0) == JDR_OK;
    free(work);
    return ok;
}
#endif

static bool decode(download_t *download, unsigned max_width, unsigned max_height, browser_image_t *out)
{
    const uint8_t *data = download->data;
    if (download->used >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4))
        return decode_webp(download, max_width, max_height, out);
    if (download->used >= 4 && data[0] == 0x89 && !memcmp(data + 1, "PNG", 3))
        return decode_png(download, max_width, max_height, out);
    if (download->used >= 2 && data[0] == 0xff && data[1] == 0xd8)
        return decode_jpeg(download, max_width, max_height, out);
    return false;
}

bool browser_image_fetch(const char *url, unsigned max_width, unsigned max_height,
                         bool (*cancelled)(void *), void *context, browser_image_t *out)
{
    if (!out) return false;
    *out = (browser_image_t){0};
    if (!url || !output_fits(max_width, max_height)) return false;
    download_t download = {.cancelled = cancelled, .context = context};
    const web_image_sink_t sink = {.ctx = &download, .begin = download_begin, .chunk = download_chunk,
                                   .cancelled = download_cancelled};
    bool loaded = web_fetch_image(url, &sink, IMAGE_BYTES) && !download_cancelled(&download);
    bool ok = loaded && decode(&download, max_width, max_height, out);
#ifdef ESP_PLATFORM
    if (loaded && !ok && !download_cancelled(&download))
        ESP_LOGW("daylight_image", "Unsupported or invalid image (%zu bytes)", download.used);
#endif
    free(download.data);
    if (!ok || download_cancelled(&download)) {
        browser_image_free(out);
        return false;
    }
    return true;
}
