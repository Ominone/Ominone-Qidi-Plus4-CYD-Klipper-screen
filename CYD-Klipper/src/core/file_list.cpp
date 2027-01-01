#ifdef CYD_DECK_UI
#include "file_list.h"
#include "moonraker.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include "../conf/global_config.h"
#include <UrlEncode.h>
#include <algorithm>
#include <esp_heap_caps.h>
#include <vector>

// The list can be long, and the normal memory is scarce
struct PsramAllocator : ArduinoJson::Allocator {
    void* allocate(size_t size) override { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM); }
    void deallocate(void* pointer) override { heap_caps_free(pointer); }
    void* reallocate(void* pointer, size_t size) override { return heap_caps_realloc(pointer, size, MALLOC_CAP_SPIRAM); }
};

static PsramAllocator psram;

static char* copy(const char* text)
{
    char* result = (char*)heap_caps_malloc(strlen(text) + 1, MALLOC_CAP_SPIRAM);
    if (result != NULL) strcpy(result, text);
    return result;
}

static void read_details(FileEntry* entry)
{
    JsonDocument filter;
    JsonObject wanted = filter["result"].to<JsonObject>();
    for (const char* name : {"estimated_time", "filament_type", "filament_weight_total"}) wanted[name] = true;
    JsonObject wanted_picture = wanted["thumbnails"].add<JsonObject>();
    wanted_picture["width"] = true;
    wanted_picture["relative_path"] = true;
    JsonDocument doc(&psram);

    if (moonraker_request("/server/files/metadata?filename=" + urlEncode(entry->path), false, 4000, &doc, &filter) != 200)
    {
        return;
    }

    JsonObject result = doc["result"];
    entry->seconds = result["estimated_time"] | 0.0f;
    entry->grams = result["filament_weight_total"] | 0.0f;
    strlcpy(entry->material, result["filament_type"] | "", sizeof(entry->material));

    // Files with several filaments say "PLA;PLA;PETG"
    char* more = strchr(entry->material, ';');
    if (more != NULL) *more = '\0';

    const char* best = NULL;
    int best_width = 0;

    for (JsonObject picture : result["thumbnails"].as<JsonArray>())
    {
        const char* path = picture["relative_path"] | "";
        int width = picture["width"] | 0;
        size_t length = strlen(path);

        // The largest one that is still quick to load
        if (length > 4 && strcasecmp(path + length - 4, ".png") == 0 && width > best_width && width <= 600)
        {
            best = path;
            best_width = width;
        }
    }

    if (best != NULL)
    {
        const char* slash = strrchr(entry->path, '/');
        String folder = slash != NULL ? String(entry->path).substring(0, slash - entry->path + 1) : "";
        entry->picture = copy((folder + best).c_str());
    }
}

static void details_task(void* param)
{
    FilePage* page = (FilePage*)param;

    for (int i = 0; i < page->count && !page->cancelled; i++)
    {
        read_details(&page->entries[i]);
        page->entries[i].ready = true;
        page->version++;
        delay(10);
    }

    file_page_release(page);
    vTaskDelete(NULL);
}

static void list_klipper(FilePage* page)
{
    JsonDocument filter;
    JsonObject wanted = filter["result"].add<JsonObject>();
    wanted["path"] = true;
    wanted["modified"] = true;
    JsonDocument doc(&psram);

    if (moonraker_request("/server/files/list", false, 5000, &doc, &filter) != 200)
    {
        return;
    }

    typedef struct { const char* path; double modified; } Item;
    std::vector<Item> items;
    JsonArray files = doc["result"];
    items.reserve(files.size());

    for (JsonObject file : files)
    {
        const char* path = file["path"] | "";
        if (*path != '\0') items.push_back({path, file["modified"] | 0.0});
    }

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.modified > b.modified; });
    page->success = true;
    page->total = items.size();
    page->page = constrain(page->page, 0, max(0, (page->total - 1) / FILES_PER_PAGE));

    for (size_t i = page->page * FILES_PER_PAGE; i < items.size() && page->count < FILES_PER_PAGE; i++)
    {
        char* path = copy(items[i].path);
        if (path != NULL) page->entries[page->count++].path = path;
    }
}

FilePage* file_page_open(int number)
{
    FilePage* page = new FilePage();
    page->page = number;

    if (get_current_printer()->printer_config->printer_type == PrinterTypeKlipper)
    {
        list_klipper(page);
        page->users++;

        if (page->count == 0 || xTaskCreatePinnedToCore(details_task, "files", 6144, page, 1, NULL, 0) != pdPASS)
        {
            page->users--;
        }

        return page;
    }

    // Other printers only give names
    Files files = current_printer_get_files();
    page->success = files.success;

    for (unsigned int i = 0; i < files.count; i++)
    {
        if (page->count < FILES_PER_PAGE)
        {
            char* path = copy(files.available_files[i]);
            if (path != NULL) page->entries[page->count++].path = path;
        }

        free(files.available_files[i]);
    }

    free(files.available_files);
    page->page = 0;
    page->total = page->count;
    return page;
}

void file_page_release(FilePage* page)
{
    page->cancelled = true;

    if (--page->users > 0)
    {
        return;
    }

    for (FileEntry& entry : page->entries)
    {
        heap_caps_free(entry.path);
        heap_caps_free(entry.picture);
    }

    delete page;
}
#endif
