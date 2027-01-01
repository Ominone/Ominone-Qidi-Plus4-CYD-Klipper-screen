#ifdef CYD_SCREEN_CAMERA
#include "camera_stream.h"
#include "lv_setup.h"
#include "../demo/demo.h"
#include "../conf/global_config.h"
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <atomic>
#include <freertos/queue.h>
#include <esp_heap_caps.h>
#include <esp_jpeg_dec.h>

// Pictures are downloaded into one of these while the other is being decoded
#define JPEG_BUFFER_COUNT 2
#define JPEG_BUFFER_SIZE (512 * 1024)
#define PIXEL_BUFFER_SIZE (CAMERA_MAX_WIDTH * CAMERA_MAX_HEIGHT * sizeof(uint16_t))
#define PICTURE_TIMEOUT_MS 5000
#define MIN_FRAME_INTERVAL_MS 100
#define CAMERA_STALE_MS 8000

// Tried in order until one of them works
static const char* snapshot_urls[] = {
    ":8080/?action=snapshot",
    ":10088/webcam/?action=snapshot", // QIDI's Fluidd port
    "/webcam/?action=snapshot",
};
#define SNAPSHOT_URL_COUNT (sizeof(snapshot_urls) / sizeof(*snapshot_urls))

typedef struct {
    uint8_t* data;
    int length;
    unsigned int session;
    unsigned long fetch_ms;
} JpegPicture;

static TaskHandle_t camera_task_handle = NULL;
static TaskHandle_t decode_task_handle = NULL;
static uint8_t* jpeg_buffers[JPEG_BUFFER_COUNT] = {};
static QueueHandle_t free_buffers = NULL; // uint8_t*: buffers to download into
static QueueHandle_t pictures = NULL;     // JpegPicture: downloaded, waiting to be decoded
static std::atomic<bool> decode_failed{false};
// The UI shows one frame while the decode task fills the other. Ownership of the back frame is
// passed to the UI by setting frame_ready, and back to the task by clearing it
static CameraFrame frames[2] = {};
static int back_frame = 0;
static std::atomic<bool> frame_ready{false};
static std::atomic<bool> active{false};
// Changes when the camera is opened or closed, so pictures of an earlier session are never shown
static std::atomic<unsigned int> session{0};
static std::atomic<unsigned long> last_picture_ms{0};
static std::atomic<bool> keep_wifi_fast{false};
static char camera_host[65];
static std::atomic<int> target_width{CAMERA_MAX_WIDTH};
static std::atomic<int> target_height{CAMERA_MAX_HEIGHT};

// Some cameras pad the end of the picture, so look for the end marker instead of expecting it last
static bool is_complete_jpeg(const uint8_t* data, int length)
{
    for (int i = length - 2; i > 1 && i > length - 4096; i--)
    {
        if (data[i] == 0xFF && data[i + 1] == 0xD9)
        {
            return true;
        }
    }

    return false;
}

static int fetch_snapshot(uint8_t* jpeg_buffer, const String& url, unsigned int current_session)
{
    HTTPClient client;
    client.useHTTP10(true);
    client.setReuse(false);
    client.setConnectTimeout(2000);
    client.setTimeout(3000);

    if (!client.begin(url))
    {
        return 0;
    }

    int length = 0;

    if (client.GET() == 200)
    {
        // The camera server may not send a length, in which case it closes the connection when done
        int expected = client.getSize();
        WiFiClient* stream = client.getStreamPtr();
        unsigned long start = millis();

        while (stream != NULL && session == current_session && length < JPEG_BUFFER_SIZE && (expected < 0 || length < expected))
        {
            if (millis() - start > PICTURE_TIMEOUT_MS)
            {
                length = 0;
                break;
            }

            int available = stream->available();

            if (available > 0)
            {
                int space = JPEG_BUFFER_SIZE - length;
                int count = stream->read(jpeg_buffer + length, available < space ? available : space);
                length += count > 0 ? count : 0;
            }
            else if (!stream->connected())
            {
                break;
            }
            else
            {
                delay(2);
            }
        }

        if (session != current_session
            || length >= JPEG_BUFFER_SIZE
            || (expected >= 0 && length < expected)
            || !is_complete_jpeg(jpeg_buffer, length))
        {
            length = 0;
        }
    }

    client.end();
    return length;
}

bool camera_decode(uint8_t* jpeg, int length, CameraFrame* frame, int max_width, int max_height)
{
    if (length < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8)
    {
        return false;
    }

    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t decoder = NULL;
    jpeg_dec_io_t io = {};
    jpeg_dec_header_info_t info = {};
    io.inbuf = jpeg;
    io.inbuf_len = length;

    // The scale has to be known when opening the decoder, so read the size first
    if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK)
    {
        return false;
    }

    bool ok = jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK;
    jpeg_dec_close(decoder);

    if (!ok || info.width == 0 || info.height == 0)
    {
        return false;
    }

    int width = info.width;
    int height = info.height;

    if (width > max_width || height > max_height)
    {
        width = max_width;
        height = info.height * max_width / info.width;

        if (height > max_height)
        {
            height = max_height;
            width = info.width * max_height / info.height;
        }

        // The decoder requires multiples of 8
        width &= ~7;
        height &= ~7;
        config.scale.width = width;
        config.scale.height = height;
    }

    decoder = NULL;
    io = {};
    io.inbuf = jpeg;
    io.inbuf_len = length;

    if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK)
    {
        return false;
    }

    int output_size = 0;
    ok = jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK
        && jpeg_dec_get_outbuf_len(decoder, &output_size) == JPEG_ERR_OK
        && output_size > 0 && output_size <= PIXEL_BUFFER_SIZE
        && output_size == width * height * (int)sizeof(uint16_t);

    if (ok)
    {
        io.outbuf = (uint8_t*)frame->pixels;
        ok = jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
    }

    jpeg_dec_close(decoder);
    frame->width = width;
    frame->height = height;
    return ok;
}

// Wi-Fi power saving delays every packet, which more than doubles the download time. So it's only off while needed
static void set_fast_wifi(bool fast)
{
    static bool is_fast = false;

    if (fast != is_fast)
    {
        WiFi.setSleep(!fast);
        is_fast = fast;
    }
}

// Downloads pictures, while the decode task handles the previous one
static void camera_task(void* param)
{
    unsigned int url_index = 0;
    uint8_t* buffer = NULL;

    while (true)
    {
        if (!active || is_screen_asleep())
        {
            set_fast_wifi(keep_wifi_fast);
            delay(20);
            continue;
        }

        if (buffer == NULL && xQueueReceive(free_buffers, &buffer, pdMS_TO_TICKS(100)) != pdTRUE)
        {
            continue;
        }

        set_fast_wifi(true);
        unsigned long start = millis();
        unsigned int current_session = session;
        int length = fetch_snapshot(buffer, "http://" + String(camera_host) + snapshot_urls[url_index], current_session);

        if (session != current_session)
        {
            continue;
        }

        if (length > 0)
        {
            JpegPicture picture = {buffer, length, current_session, millis() - start};
            xQueueSend(pictures, &picture, portMAX_DELAY);
            buffer = NULL;
        }

        if (length <= 0 || decode_failed.exchange(false))
        {
            url_index = (url_index + 1) % SNAPSHOT_URL_COUNT;
            delay(500);
        }

        // Always leave some time for other tasks
        unsigned long elapsed = millis() - start;
        delay(elapsed + 10 < MIN_FRAME_INTERVAL_MS ? MIN_FRAME_INTERVAL_MS - elapsed : 10);
    }
}

static void decode_task(void* param)
{
    JpegPicture picture;

    while (true)
    {
        xQueueReceive(pictures, &picture, portMAX_DELAY);

        // Wait until the UI has picked up the last frame
        while (frame_ready && session == picture.session)
        {
            delay(5);
        }

        if (session == picture.session)
        {
            unsigned long start = millis();
            bool decoded = camera_decode(picture.data, picture.length, &frames[back_frame], target_width, target_height);

            if (session == picture.session)
            {
                if (decoded)
                {
                    LOG_F(("Camera picture: %d bytes, download %lu ms, decode %lu ms\n", picture.length, picture.fetch_ms, millis() - start));
                    last_picture_ms = millis();
                    frame_ready = true;
                }
                else
                {
                    decode_failed = true;
                }
            }
        }

        xQueueSend(free_buffers, &picture.data, portMAX_DELAY);
        delay(5);
    }
}

bool camera_stream_start(const char* host, int max_width, int max_height)
{
    if (free_buffers == NULL)
    {
        free_buffers = xQueueCreate(JPEG_BUFFER_COUNT, sizeof(uint8_t*));
    }

    if (pictures == NULL)
    {
        pictures = xQueueCreate(JPEG_BUFFER_COUNT, sizeof(JpegPicture));
    }

    if (free_buffers == NULL || pictures == NULL)
    {
        return false;
    }

    for (int i = 0; i < JPEG_BUFFER_COUNT; i++)
    {
        if (jpeg_buffers[i] == NULL)
        {
            jpeg_buffers[i] = (uint8_t*)heap_caps_malloc(JPEG_BUFFER_SIZE, MALLOC_CAP_SPIRAM);

            if (jpeg_buffers[i] == NULL)
            {
                return false;
            }

            xQueueSend(free_buffers, &jpeg_buffers[i], 0);
        }
    }

    for (int i = 0; i < 2; i++)
    {
        if (frames[i].pixels == NULL)
        {
            frames[i].pixels = (uint16_t*)heap_caps_aligned_alloc(16, PIXEL_BUFFER_SIZE, MALLOC_CAP_SPIRAM);
        }
    }

    if (frames[0].pixels == NULL || frames[1].pixels == NULL)
    {
        return false;
    }

    if (decode_task_handle == NULL
        && xTaskCreatePinnedToCore(decode_task, "camera_decode", 8192, NULL, 1, &decode_task_handle, 0) != pdPASS)
    {
        decode_task_handle = NULL;
        return false;
    }

    // Higher priority than decoding: it mostly waits, and should pick up data as soon as it arrives
    if (camera_task_handle == NULL
        && xTaskCreatePinnedToCore(camera_task, "camera", 8192, NULL, 2, &camera_task_handle, 0) != pdPASS)
    {
        camera_task_handle = NULL;
        return false;
    }

    if (!active)
    {
        strlcpy(camera_host, host, sizeof(camera_host));
        target_width = max_width;
        target_height = max_height;
        last_picture_ms = millis();
        frame_ready = false;
        session++;
        active = true;
    }

    return true;
}

void camera_stream_keep_wifi_fast(bool fast)
{
    keep_wifi_fast = fast;
}

void camera_stream_stop()
{
    active = false;
    session++;
}

bool camera_stream_get_frame(CameraFrame* frame)
{
    if (!frame_ready)
    {
        return false;
    }

    *frame = frames[back_frame];
    back_frame = 1 - back_frame;
    frame_ready = false;
    return true;
}

bool camera_stream_is_old()
{
    unsigned long age = camera_stream_age_ms();
    // Without Wi-Fi the picture certainly isn't live, so don't wait to say so
    return age > CAMERA_STALE_MS || (age > 1500 && !demo_is_on() && WiFi.status() != WL_CONNECTED);
}

unsigned long camera_stream_age_ms()
{
    return millis() - last_picture_ms;
}
#endif
