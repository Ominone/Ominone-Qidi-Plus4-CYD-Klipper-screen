#ifdef CYD_SCREEN_CAMERA
#include "graph_loader.h"
#include "camera_stream.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include "../conf/global_config.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <atomic>
#include <algorithm>
#include <esp_heap_caps.h>
#include <UrlEncode.h>
#include <miniz.h>

#define GRAPH_FOLDER "ShakeTune_results/"
#define READ_TIMEOUT_MS 10000
#define INPUT_SIZE 4096
#define MAX_SOURCE_SIZE 4096
#define MAX_ZOOM_SIZE 2047 // Limit of LVGL's images
#define MAX_ZOOM_SCALE 0.75f
#define KEEP_FREE (512 * 1024)

struct GraphJob {
    std::atomic<int> users{2}; // The interface and the task. The last one frees the job
    std::atomic<bool> cancelled{false};
    std::atomic<int> state{GraphStateLoading};
    std::atomic<int> progress{0};
    const char* error = "";
    String url;
    String key;
    int max_width;
    int max_height;
    bool blend = false; // Mix transparent parts with the background
    uint8_t background[3] = {};
    GraphPicture whole = {};
    GraphPicture zoomed = {};
};

// ---------------------------------------------------------------- scaling

// Averages rows of RGB pixels into a smaller picture. Weights add up to 256 in both directions
class Scaler
{
    private:
        int source_width = 0;
        int source_height = 0;
        int row = 0;
        GraphPicture* output = NULL;
        uint16_t* target = NULL; // Per source pixel: target pixel, weight there, weight in the next one
        uint16_t* line = NULL;
        uint32_t* sum = NULL;

        static void split(int index, int source, int size, int* first, int* weight, int* next_weight)
        {
            int begin = (int64_t)index * size * 256 / source;
            int end = (int64_t)(index + 1) * size * 256 / source;
            *first = begin >> 8;
            int border = (*first + 1) << 8;
            *weight = std::min(end, border) - begin;
            *next_weight = std::max(end - border, 0);
        }

        void write_row(int y)
        {
            uint16_t* pixel = output->pixels + (size_t)y * output->width;

            for (int i = 0; i < output->width * 3; i += 3)
            {
                uint32_t r = (sum[i] + 0x8000) >> 16;
                uint32_t g = (sum[i + 1] + 0x8000) >> 16;
                uint32_t b = (sum[i + 2] + 0x8000) >> 16;
                *pixel++ = ((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255);
            }
        }

    public:
        ~Scaler()
        {
            free(target);
            free(line);
            free(sum);
        }

        bool begin(int width, int height, float scale, GraphPicture* picture)
        {
            source_width = width;
            source_height = height;
            output = picture;
            picture->width = std::max(1, (int)(width * scale));
            picture->height = std::max(1, (int)(height * scale));
            // One extra pixel, because the last one can have a next one with weight 0
            size_t values = (picture->width + 1) * 3;
            target = (uint16_t*)heap_caps_malloc(width * 3 * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
            line = (uint16_t*)heap_caps_malloc(values * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
            sum = (uint32_t*)heap_caps_calloc(values, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
            picture->pixels = (uint16_t*)heap_caps_malloc((size_t)picture->width * picture->height * sizeof(uint16_t), MALLOC_CAP_SPIRAM);

            if (target == NULL || line == NULL || sum == NULL || picture->pixels == NULL)
            {
                return false;
            }

            for (int x = 0; x < width; x++)
            {
                int first, weight, next_weight;
                split(x, width, picture->width, &first, &weight, &next_weight);
                target[x * 3] = first * 3;
                target[x * 3 + 1] = weight;
                target[x * 3 + 2] = next_weight;
            }

            return true;
        }

        void add_row(const uint8_t* pixels, int bytes_per_pixel)
        {
            if (output == NULL || row >= source_height)
            {
                return;
            }

            const int values = output->width * 3;
            memset(line, 0, (values + 3) * sizeof(uint16_t));

            for (int x = 0; x < source_width; x++, pixels += bytes_per_pixel)
            {
                const uint16_t* t = target + x * 3;
                uint16_t* to = line + t[0];
                const int weight = t[1];
                const int next_weight = t[2];
                to[0] += pixels[0] * weight;
                to[1] += pixels[1] * weight;
                to[2] += pixels[2] * weight;

                if (next_weight != 0)
                {
                    to[3] += pixels[0] * next_weight;
                    to[4] += pixels[1] * next_weight;
                    to[5] += pixels[2] * next_weight;
                }
            }

            int first, weight, next_weight;
            split(row, source_height, output->height, &first, &weight, &next_weight);
            bool complete = ((int64_t)(row + 1) * output->height * 256 / source_height) >= ((first + 1) << 8);

            for (int i = 0; i < values; i++)
            {
                sum[i] += line[i] * weight;
            }

            if (complete)
            {
                write_row(first);

                for (int i = 0; i < values; i++)
                {
                    sum[i] = line[i] * next_weight;
                }
            }

            row++;
        }
};

// ---------------------------------------------------------------- PNG

class PngReader
{
    private:
        GraphJob* job;
        WiFiClient* stream;
        tinfl_decompressor* inflator = NULL;
        uint8_t* window = NULL;
        uint8_t* input = NULL;
        uint8_t* rows[2] = {};
        uint8_t* blended = NULL;
        size_t window_position = 0;
        size_t row_position = 0;
        size_t row_size = 0;
        int bytes_per_pixel = 0;
        int width = 0;
        int height = 0;
        int row = 0;
        bool inflated = false;
        Scaler whole;
        Scaler zoomed;
        bool has_zoomed = false;

        bool read(uint8_t* buffer, size_t length)
        {
            unsigned long last = millis();

            while (length > 0)
            {
                if (job->cancelled || millis() - last > READ_TIMEOUT_MS)
                {
                    return false;
                }

                int available = stream->available();

                if (available > 0)
                {
                    int count = stream->read(buffer, std::min((size_t)available, length));

                    if (count > 0)
                    {
                        buffer += count;
                        length -= count;
                        last = millis();
                    }
                }
                else if (!stream->connected())
                {
                    return false;
                }
                else
                {
                    delay(2);
                }
            }

            return true;
        }

        static uint32_t big_endian(const uint8_t* data)
        {
            return (uint32_t)data[0] << 24 | data[1] << 16 | data[2] << 8 | data[3];
        }

        bool begin_picture(const uint8_t* header)
        {
            width = big_endian(header);
            height = big_endian(header + 4);
            bytes_per_pixel = header[9] == 6 ? 4 : 3;

            // 8 bits per color, RGB with or without transparency, not interlaced
            if (width < 1 || height < 1 || width > MAX_SOURCE_SIZE || height > MAX_SOURCE_SIZE
                || header[8] != 8 || (header[9] != 2 && header[9] != 6) || header[12] != 0)
            {
                job->error = "This kind of picture isn't supported";
                return false;
            }

            job->error = "Not enough memory for this graph";
            row_size = 1 + (size_t)width * bytes_per_pixel;
            inflator = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
            window = (uint8_t*)heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_SPIRAM);
            rows[0] = (uint8_t*)heap_caps_calloc(1, row_size, MALLOC_CAP_SPIRAM);
            rows[1] = (uint8_t*)heap_caps_calloc(1, row_size, MALLOC_CAP_SPIRAM);

            if (job->blend && bytes_per_pixel == 4)
            {
                blended = (uint8_t*)heap_caps_malloc(width * 3, MALLOC_CAP_SPIRAM);
            }

            if (inflator == NULL || window == NULL || rows[0] == NULL || rows[1] == NULL || (blended == NULL && job->blend && bytes_per_pixel == 4))
            {
                return false;
            }

            tinfl_init(inflator);
            float whole_scale = std::min(1.0f, std::min((float)job->max_width / width, (float)job->max_height / height));

            if (!whole.begin(width, height, whole_scale, &job->whole))
            {
                return false;
            }

            // The zoomed one is as large as is useful and fits in memory. Without it, the whole graph can still be shown
            size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
            float pixels = largest > KEEP_FREE ? (largest - KEEP_FREE) / sizeof(uint16_t) : 0;
            float scale = std::min(MAX_ZOOM_SCALE, sqrtf(pixels / width / height));
            scale = std::min(scale, (float)MAX_ZOOM_SIZE / std::max(width, height));

            if (scale > whole_scale * 1.2f && !job->blend)
            {
                has_zoomed = zoomed.begin(width, height, scale, &job->zoomed);

                if (!has_zoomed)
                {
                    free(job->zoomed.pixels);
                    job->zoomed.pixels = NULL;
                }
            }

            LOG_F(("Graph: %dx%d, whole %dx%d, zoomed %dx%d\n", width, height, job->whole.width, job->whole.height,
                has_zoomed ? job->zoomed.width : 0, has_zoomed ? job->zoomed.height : 0))
            job->error = "The graph couldn't be read";
            return true;
        }

        bool finish_row()
        {
            uint8_t* data = rows[row & 1] + 1;
            const uint8_t* above = rows[(row + 1) & 1] + 1;
            const int size = row_size - 1;
            const int bpp = bytes_per_pixel;

            switch (data[-1])
            {
                case 0:
                    break;
                case 1:
                    for (int i = bpp; i < size; i++) data[i] += data[i - bpp];
                    break;
                case 2:
                    for (int i = 0; i < size; i++) data[i] += above[i];
                    break;
                case 3:
                    for (int i = 0; i < bpp; i++) data[i] += above[i] / 2;
                    for (int i = bpp; i < size; i++) data[i] += (data[i - bpp] + above[i]) / 2;
                    break;
                case 4:
                    for (int i = 0; i < bpp; i++) data[i] += above[i];
                    for (int i = bpp; i < size; i++)
                    {
                        int a = data[i - bpp], b = above[i], c = above[i - bpp];
                        int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
                        data[i] += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                    }
                    break;
                default:
                    return false;
            }

            // Transparency is ignored, because Shake&Tune's graphs have a solid background
            if (blended != NULL)
            {
                // A copy, because the next row needs the original
                for (int i = 0; i < width * 3; i++)
                {
                    const int alpha = data[i / 3 * 4 + 3];
                    blended[i] = (data[i / 3 * 4 + i % 3] * alpha + job->background[i % 3] * (255 - alpha)) / 255;
                }

                whole.add_row(blended, 3);
            }
            else
            {
                whole.add_row(data, bpp);
            }

            if (has_zoomed)
            {
                zoomed.add_row(data, bpp);
            }

            row++;
            job->progress = row * 100 / height;
            return true;
        }

        bool add_pixels(const uint8_t* data, size_t length)
        {
            while (length > 0 && row < height)
            {
                size_t count = std::min(length, row_size - row_position);
                memcpy(rows[row & 1] + row_position, data, count);
                row_position += count;
                data += count;
                length -= count;

                if (row_position == row_size)
                {
                    row_position = 0;

                    if (!finish_row())
                    {
                        return false;
                    }
                }
            }

            return true;
        }

        bool inflate(const uint8_t* data, size_t length)
        {
            tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;

            while (!inflated && (length > 0 || status == TINFL_STATUS_HAS_MORE_OUTPUT))
            {
                size_t input_size = length;
                size_t output_size = TINFL_LZ_DICT_SIZE - window_position;
                status = tinfl_decompress(inflator, data, &input_size, window, window + window_position, &output_size,
                    TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
                data += input_size;
                length -= input_size;

                if (status < TINFL_STATUS_DONE || !add_pixels(window + window_position, output_size))
                {
                    return false;
                }

                window_position = (window_position + output_size) % TINFL_LZ_DICT_SIZE;
                inflated = status == TINFL_STATUS_DONE;
                // Let the printer's data and the watchdog have their turn
                delay(1);
            }

            return true;
        }

    public:
        PngReader(GraphJob* job, WiFiClient* stream) : job(job), stream(stream) {}

        ~PngReader()
        {
            free(inflator);
            free(window);
            free(input);
            free(rows[0]);
            free(rows[1]);
            free(blended);
        }

        bool load()
        {
            static const uint8_t signature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
            uint8_t header[13];
            input = (uint8_t*)heap_caps_malloc(INPUT_SIZE, MALLOC_CAP_SPIRAM);
            job->error = "The graph couldn't be read";

            if (input == NULL || !read(header, 8) || memcmp(header, signature, 8) != 0)
            {
                return false;
            }

            while (row < height || height == 0)
            {
                if (!read(header, 8))
                {
                    return false;
                }

                uint32_t length = big_endian(header);
                bool is_header = memcmp(header + 4, "IHDR", 4) == 0;
                bool is_data = memcmp(header + 4, "IDAT", 4) == 0;

                if (is_header)
                {
                    if (length != 13 || height != 0 || !read(header, 13) || !begin_picture(header))
                    {
                        return false;
                    }

                    length = 0;
                }
                else if (height == 0 || memcmp(header + 4, "IEND", 4) == 0)
                {
                    return false;
                }

                while (length > 0)
                {
                    size_t count = std::min(length, (uint32_t)INPUT_SIZE);

                    if (!read(input, count) || (is_data && !inflate(input, count)))
                    {
                        return false;
                    }

                    length -= count;
                }

                // Checksum
                if (row < height && !read(header, 4))
                {
                    return false;
                }
            }

            return true;
        }
};

// ---------------------------------------------------------------- loading

static void load_task(void* param)
{
    GraphJob* job = (GraphJob*)param;
    unsigned long start = millis();
    bool ok = false;
    camera_stream_keep_wifi_fast(true);

    // Own block, so that everything in it is cleaned up before the task deletes itself
    {
        HTTPClient client;
        client.useHTTP10(true);
        client.setReuse(false);
        client.setConnectTimeout(3000);
        client.setTimeout(READ_TIMEOUT_MS);
        job->error = "The printer didn't answer";

        if (client.begin(job->url))
        {
            if (!job->key.isEmpty())
            {
                client.addHeader("X-Api-Key", job->key);
            }

            int code = client.GET();

            if (code == 200)
            {
                PngReader reader(job, client.getStreamPtr());
                ok = reader.load();
            }
            else if (code > 0)
            {
                job->error = "The printer couldn't find this graph";
            }
        }

        client.end();
    }

    camera_stream_keep_wifi_fast(false);
    LOG_F(("Graph: %s after %lu ms\n", ok ? "ready" : job->cancelled ? "cancelled" : job->error, millis() - start))
    job->state = ok ? GraphStateReady : GraphStateFailed;
    graph_release(job);
    vTaskDelete(NULL);
}

static GraphJob* start_load(const String& path, int max_width, int max_height, bool blend, uint32_t background)
{
    PrinterConfiguration* config = get_current_printer()->printer_config;
    GraphJob* job = new GraphJob();
    job->url = "http://" + String(config->printer_host) + ":" + String(config->klipper_port) + "/server/files/" + path;
    job->blend = blend;
    job->background[0] = background >> 16;
    job->background[1] = background >> 8;
    job->background[2] = background;
    job->key = config->auth_configured ? config->printer_auth : "";
    job->max_width = max_width;
    job->max_height = max_height;

    if (xTaskCreatePinnedToCore(load_task, "graph", 8192, job, 1, NULL, 0) != pdPASS)
    {
        delete job;
        return NULL;
    }

    return job;
}

GraphJob* graph_load(const char* path, int max_width, int max_height)
{
    return start_load(String("config/") + path, max_width, max_height, false, 0);
}

GraphJob* file_picture_load(const char* path, int max_width, int max_height, uint32_t background)
{
    return start_load("gcodes/" + urlEncode(path), max_width, max_height, true, background);
}

void graph_release(GraphJob* job)
{
    job->cancelled = true;

    if (--job->users == 0)
    {
        free(job->whole.pixels);
        free(job->zoomed.pixels);
        delete job;
    }
}

GraphState graph_state(GraphJob* job) { return (GraphState)job->state.load(); }
int graph_progress(GraphJob* job) { return job->progress; }
const char* graph_error(GraphJob* job) { return job->error; }
const GraphPicture* graph_whole(GraphJob* job) { return &job->whole; }
const GraphPicture* graph_zoomed(GraphJob* job) { return &job->zoomed; }

// ---------------------------------------------------------------- list

// beltscomparison_20261220_193547.png, inputshaper_20261220_194128_X.png
static bool describe(const char* path, GraphFile* file)
{
    const char* name = strrchr(path, '/') + 1;
    const char* stamp = strchr(name, '_');
    int year, month, day, hour, minute, second;
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    // Only names that can go into a web address as they are
    for (const char* c = path; *c != '\0'; c++)
    {
        if (!isalnum(*c) && strchr("/_-.", *c) == NULL)
        {
            return false;
        }
    }

    if (stamp == NULL || strlen(path) >= sizeof(file->path)
        || sscanf(stamp, "_%4d%2d%2d_%2d%2d%2d", &year, &month, &day, &hour, &minute, &second) != 6 || month < 1 || month > 12)
    {
        return false;
    }

    strcpy(file->path, path);
    strlcpy(file->stamp, stamp + 1, sizeof(file->stamp));
    snprintf(file->date, sizeof(file->date), "%s %d, %d:%02d %s", months[month - 1], day, (hour + 11) % 12 + 1, minute, hour < 12 ? "AM" : "PM");

    const char* axis = strlen(stamp) > 16 && stamp[16] == '_' ? stamp + 17 : "";

    if (strncmp(name, "belts", 5) == 0)
    {
        strcpy(file->title, "Belt comparison");
    }
    else if (strncmp(name, "inputshaper", 11) == 0)
    {
        snprintf(file->title, sizeof(file->title), isalpha(axis[0]) && axis[1] == '.' ? "Input shaper, %c axis" : "Input shaper", axis[0]);
    }
    else if (strncmp(name, "vibrations", 10) == 0)
    {
        strcpy(file->title, "Vibrations");
    }
    else
    {
        snprintf(file->title, sizeof(file->title), "%.*s", (int)(stamp - name), name);
    }

    return true;
}

int graph_list(GraphFile* files, int max)
{
    PrinterConfiguration* config = get_current_printer()->printer_config;
    HTTPClient client;
    client.useHTTP10(true);
    client.setConnectTimeout(2000);
    client.setTimeout(3000);
    client.begin("http://" + String(config->printer_host) + ":" + String(config->klipper_port) + "/server/files/list?root=config");

    if (config->auth_configured)
    {
        client.addHeader("X-Api-Key", config->printer_auth);
    }

    if (client.GET() != 200)
    {
        return -1;
    }

    JsonDocument filter;
    filter["result"][0]["path"] = true;
    JsonDocument doc;

    if (deserializeJson(doc, client.getStream(), DeserializationOption::Filter(filter)))
    {
        return -1;
    }

    int count = 0;
    GraphFile file;

    for (JsonObject entry : doc["result"].as<JsonArray>())
    {
        const char* path = entry["path"];
        size_t length = path != NULL ? strlen(path) : 0;

        if (length < 5 || strncmp(path, GRAPH_FOLDER, strlen(GRAPH_FOLDER)) != 0 || strcmp(path + length - 4, ".png") != 0 || !describe(path, &file))
        {
            continue;
        }

        // Insert in order, newest first. Drops the oldest if there are too many
        int position = 0;

        while (position < count && strcmp(files[position].stamp, file.stamp) >= 0)
        {
            position++;
        }

        if (position < max)
        {
            count = std::min(count + 1, max);
            memmove(files + position + 1, files + position, sizeof(GraphFile) * (count - 1 - position));
            files[position] = file;
        }
    }

    return count;
}
#endif
