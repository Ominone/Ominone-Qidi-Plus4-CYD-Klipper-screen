#ifdef CYD_DECK_UI
// Drawing has to keep up with a finger
#pragma GCC optimize("O3")
#include "bed_view.h"
#include "lvgl.h"
#include "ui_utils.h"
#include "nav_buttons.h"
#include "job_page.h"
#include "main_ui.h"
#include "deck/deck_ui.h"
#include "../conf/global_config.h"
#include "../core/bed_level.h"
#include "../core/current_printer.h"
#include "../core/moonraker.h"
#include "../core/printer_integration.hpp"
#include "../core/printer_job.h"
#include "../core/semaphore.h"
#include <algorithm>
#include <esp_heap_caps.h>
#include <math.h>

LV_FONT_DECLARE(deck_font_small);
LV_FONT_DECLARE(deck_font_mid);

#define VIEW_WIDTH 556
#define VIEW_HEIGHT (CYD_SCREEN_HEIGHT_PX - DECK_TABS_HEIGHT_PX)
#define MAX_MESHES 4
#define MAX_POINTS 32 // Per side
#define MIN_RANGE 0.1f // In mm. A flatter bed is drawn flatter, instead of looking just as bad
#define DEFAULT_YAW 0.6f
#define DEFAULT_PITCH 0.6f
#define BACKGROUND 0x11161B
#define MUTED 0xB4BFC8

typedef struct {
    char name[24];
    int columns;
    int rows;
    float min_x, max_x, min_y, max_y;
    float lowest, highest;
    int lowest_at, highest_at;
    float z[MAX_POINTS * MAX_POINTS];
} Mesh;

typedef struct {
    float x, y;   // On the screen
    float depth;  // Larger is closer
} Point;

typedef struct {
    float depth;
    int16_t column, row;
} Cell;

// Everything of the open page
typedef struct {
    Mesh meshes[MAX_MESHES];
    int count;
    int current;
    float yaw, pitch;
    Point points[MAX_POINTS * MAX_POINTS];
    Cell cells[MAX_POINTS * MAX_POINTS];
    bool drawn[MAX_POINTS * MAX_POINTS]; // Per cell
    lv_img_dsc_t picture;
    lv_obj_t* image;
    lv_obj_t* highest_label;
    lv_obj_t* lowest_label;
    lv_obj_t* front_label;
    lv_obj_t* back_label;
    lv_obj_t* values;
    lv_obj_t* title;
    bool unsaved;        // The mesh of the whole bed is new, and not in the printer's config yet
    lv_obj_t* hint;
    lv_obj_t* save_button;
} View;

static View* view = NULL;
static uint16_t* pixels = NULL;

// ---------------------------------------------------------------- drawing

typedef struct { int r, g, b; } Color;

// Blue is low, white is in the middle, orange is high
static Color height_color(const Mesh* mesh, float z)
{
    static const Color low = {62, 134, 232}, middle = {226, 230, 234}, high = {245, 120, 50};
    float half = std::max(mesh->highest - mesh->lowest, MIN_RANGE) / 2;
    float t = std::min(1.0f, std::max(-1.0f, (z - (mesh->highest + mesh->lowest) / 2) / half));
    const Color* end = t < 0 ? &low : &high;
    t = fabsf(t);
    return {(int)(middle.r + (end->r - middle.r) * t), (int)(middle.g + (end->g - middle.g) * t), (int)(middle.b + (end->b - middle.b) * t)};
}

static uint16_t to_565(Color c)
{
    return (c.r >> 3) << 11 | (c.g >> 2) << 5 | (c.b >> 3);
}

static inline void blend(int x, int y, Color c, int amount) // 0 to 256
{
    if (x < 0 || y < 0 || x >= VIEW_WIDTH || y >= VIEW_HEIGHT)
    {
        return;
    }

    uint16_t* p = pixels + y * VIEW_WIDTH + x;
    int r = (*p >> 11) << 3, g = ((*p >> 5) & 63) << 2, b = (*p & 31) << 3;
    *p = to_565({r + (((c.r - r) * amount) >> 8), g + (((c.g - g) * amount) >> 8), b + (((c.b - b) * amount) >> 8)});
}

// Smooth line of about 1.5 pixels wide
static void draw_line(Point a, Point b, Color c)
{
    bool steep = fabsf(b.y - a.y) > fabsf(b.x - a.x);

    if (steep)
    {
        std::swap(a.x, a.y);
        std::swap(b.x, b.y);
    }

    if (a.x > b.x)
    {
        std::swap(a, b);
    }

    // Three pixels per step, in 1/256 pixel
    int first = lroundf(a.x), last = lroundf(b.x);
    float slope = b.x - a.x > 0.01f ? (b.y - a.y) / (b.x - a.x) : 0;
    int step = lroundf(slope * 256);
    int y = lroundf((a.y + slope * (first - a.x)) * 256);

    for (int x = first; x <= last; x++, y += step)
    {
        int middle = (y + 128) >> 8;
        int offset = y - middle * 256; // -128 to 127
        int above = 64 - offset, below = 64 + offset;
        blend(steep ? middle : x, steep ? x : middle, c, 256);
        if (above > 0) blend(steep ? middle - 1 : x, steep ? x : middle - 1, c, above);
        if (below > 0) blend(steep ? middle + 1 : x, steep ? x : middle + 1, c, below);
    }
}

static void fill_triangle(const Point& a, const Point& b, const Point& c, uint16_t color)
{
    const Point* p[3] = {&a, &b, &c};
    std::sort(p, p + 3, [](const Point* m, const Point* n) { return m->y < n->y; });

    for (int y = std::max(0, (int)ceilf(p[0]->y)); y <= std::min(VIEW_HEIGHT - 1, (int)floorf(p[2]->y)); y++)
    {
        auto cross = [y](const Point* m, const Point* n) { return n->y - m->y < 0.001f ? m->x : m->x + (n->x - m->x) * (y - m->y) / (n->y - m->y); };
        float left = cross(p[0], p[2]);
        float right = y < p[1]->y ? cross(p[0], p[1]) : cross(p[1], p[2]);

        if (left > right)
        {
            std::swap(left, right);
        }

        int first = std::max(0, (int)floorf(left));
        int last = std::min(VIEW_WIDTH - 1, (int)ceilf(right));

        if (first <= last)
        {
            std::fill(pixels + y * VIEW_WIDTH + first, pixels + y * VIEW_WIDTH + last + 1, color);
        }
    }
}

// x and y from -0.5 to 0.5, z from about -0.5 to 0.5 for the range of heights
static Point project(float x, float y, float z)
{
    const float size = 360;
    const float height = 120;
    float across = x * cosf(view->yaw) - y * sinf(view->yaw);
    float away = x * sinf(view->yaw) + y * cosf(view->yaw);
    float s = sinf(view->pitch), c = cosf(view->pitch);
    return {VIEW_WIDTH / 2 + across * size, VIEW_HEIGHT / 2 - away * size * s - z * height * c, -away * c + z * s * height / size};
}

static void place_label(lv_obj_t* label, Point p, int offset)
{
    lv_obj_update_layout(label);
    int w = lv_obj_get_width(label);
    int h = lv_obj_get_height(label);
    lv_obj_set_pos(label, LV_CLAMP(0, (int)p.x - w / 2, VIEW_WIDTH - w), LV_CLAMP(0, (int)p.y + offset - h / 2, VIEW_HEIGHT - h));
}

static void draw()
{
    const Mesh* mesh = &view->meshes[view->current];
    const int columns = mesh->columns, rows = mesh->rows;
    const float width = mesh->max_x - mesh->min_x, depth = mesh->max_y - mesh->min_y;
    const float longest = std::max(width, depth);
    const float middle = (mesh->highest + mesh->lowest) / 2;
    const float range = std::max(mesh->highest - mesh->lowest, MIN_RANGE);
    std::fill(pixels, pixels + VIEW_WIDTH * VIEW_HEIGHT, to_565({0x11, 0x16, 0x1B}));

    for (int row = 0; row < rows; row++)
    {
        for (int column = 0; column < columns; column++)
        {
            int i = row * columns + column;
            view->points[i] = project(((float)column / (columns - 1) - 0.5f) * width / longest,
                ((float)row / (rows - 1) - 0.5f) * depth / longest, (mesh->z[i] - middle) / range);
        }
    }

    // From back to front, so that closer parts cover the ones behind them
    int count = 0;

    for (int row = 0; row < rows - 1; row++)
    {
        for (int column = 0; column < columns - 1; column++)
        {
            int i = row * columns + column;
            float d = view->points[i].depth + view->points[i + 1].depth + view->points[i + columns].depth + view->points[i + columns + 1].depth;
            view->cells[count++] = {d, (int16_t)column, (int16_t)row};
        }
    }

    std::sort(view->cells, view->cells + count, [](const Cell& a, const Cell& b) { return a.depth < b.depth; });

    memset(view->drawn, 0, sizeof(view->drawn));

    for (int n = 0; n < count; n++)
    {
        int corners[4];
        corners[0] = view->cells[n].row * columns + view->cells[n].column;
        corners[1] = corners[0] + 1;
        corners[2] = corners[0] + columns + 1;
        corners[3] = corners[0] + columns;
        const Point* p = view->points;
        float z = (mesh->z[corners[0]] + mesh->z[corners[1]] + mesh->z[corners[2]] + mesh->z[corners[3]]) / 4;
        Color c = height_color(mesh, z);
        uint16_t fill = to_565({c.r * 2 / 5, c.g * 2 / 5, c.b * 2 / 5});
        fill_triangle(p[corners[0]], p[corners[1]], p[corners[2]], fill);
        fill_triangle(p[corners[0]], p[corners[2]], p[corners[3]], fill);

        // Two cells share a line. The last one draws it, or it would be half covered again
        const int row = view->cells[n].row, column = view->cells[n].column;
        const bool last[4] = {
            row == 0 || view->drawn[corners[0] - columns],
            column == columns - 2 || view->drawn[corners[0] + 1],
            row == rows - 2 || view->drawn[corners[0] + columns],
            column == 0 || view->drawn[corners[0] - 1],
        };
        view->drawn[corners[0]] = true;

        for (int k = 0; k < 4; k++)
        {
            if (!last[k])
            {
                continue;
            }

            int a = corners[k], b = corners[(k + 1) % 4];
            draw_line(p[a], p[b], height_color(mesh, (mesh->z[a] + mesh->z[b]) / 2));
        }
    }

    // Markers for the extremes, on top of everything
    for (int at : {mesh->highest_at, mesh->lowest_at})
    {
        Point p = view->points[at];

        for (int y = -6; y <= 6; y++)
        {
            for (int x = -6; x <= 6; x++)
            {
                float distance = sqrtf(x * x + y * y);
                blend((int)p.x + x, (int)p.y + y, distance < 4 ? Color{255, 255, 255} : Color{0x11, 0x16, 0x1B}, (int)(std::min(1.0f, std::max(0.0f, 6.5f - distance)) * 256));
            }
        }
    }

    place_label(view->highest_label, view->points[mesh->highest_at], -20);
    place_label(view->lowest_label, view->points[mesh->lowest_at], 20);
    // Below the side that is close, and above the one that is far away
    const float label_z = 0.6f * cosf(view->yaw);
    place_label(view->front_label, project(0, -0.5f * depth / longest - 0.12f, -label_z), 0);
    place_label(view->back_label, project(0, 0.5f * depth / longest + 0.12f, label_z), 0);
    lv_obj_invalidate(view->image);
}

// ---------------------------------------------------------------- data

static bool parse_mesh(const char* name, JsonObject profile, Mesh* mesh)
{
    JsonArray rows = profile["points"];
    JsonObject area = profile["mesh_params"];
    mesh->rows = rows.size();
    mesh->columns = rows[0].size();

    if (mesh->rows < 2 || mesh->columns < 2 || mesh->rows > MAX_POINTS || mesh->columns > MAX_POINTS)
    {
        return false;
    }

    strlcpy(mesh->name, name, sizeof(mesh->name));
    mesh->min_x = area["min_x"];
    mesh->max_x = area["max_x"];
    mesh->min_y = area["min_y"];
    mesh->max_y = area["max_y"];
    mesh->lowest_at = mesh->highest_at = 0;
    int i = 0;

    for (JsonArray row : rows)
    {
        if ((int)row.size() != mesh->columns)
        {
            return false;
        }

        for (float z : row)
        {
            mesh->z[i] = z;
            if (z < mesh->z[mesh->lowest_at]) mesh->lowest_at = i;
            if (z > mesh->z[mesh->highest_at]) mesh->highest_at = i;
            i++;
        }
    }

    mesh->lowest = mesh->z[mesh->lowest_at];
    mesh->highest = mesh->z[mesh->highest_at];
    return mesh->max_x > mesh->min_x && mesh->max_y > mesh->min_y;
}

static bool load_meshes()
{
    JsonDocument filter;
    filter["result"]["status"]["bed_mesh"]["profiles"] = true;
    filter["result"]["status"]["configfile"]["save_config_pending_items"]["bed_mesh default"]["version"] = true;
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?bed_mesh=profiles&configfile=save_config_pending_items", false, 3000, &doc, &filter) != 200)
    {
        return false;
    }

    for (JsonPair profile : doc["result"]["status"]["bed_mesh"]["profiles"].as<JsonObject>())
    {
        if (view->count < MAX_MESHES && parse_mesh(profile.key().c_str(), profile.value(), &view->meshes[view->count]))
        {
            view->count++;
        }
    }

    view->unsaved = doc["result"]["status"]["configfile"]["save_config_pending_items"]["bed_mesh default"].is<JsonObject>();
#ifdef TEST_LEVEL_SCRIPT
    view->unsaved = true;
#endif

    // Start with the whole bed. The others are usually just the area of the last print. (Don't sort them: a mesh is too
    // large to copy on the stack)
    auto size = [](const Mesh& mesh) { return (mesh.max_x - mesh.min_x) * (mesh.max_y - mesh.min_y); };

    for (int i = 1; i < view->count; i++)
    {
        if (size(view->meshes[i]) > size(view->meshes[view->current]))
        {
            view->current = i;
        }
    }

    return true;
}

// ---------------------------------------------------------------- page

static void go_back(lv_event_t* e)
{
    nav_buttons_setup(PANEL_MACROS);
}

static const char* place_name(const Mesh* mesh, int at)
{
    static const char* names[] = {"front left", "front", "front right", "left", "middle", "right", "back left", "back", "back right"};
    int column = (at % mesh->columns) * 3 / mesh->columns;
    int row = (at / mesh->columns) * 3 / mesh->rows;
    return names[row * 3 + column];
}

// QIDI's names for the whole bed, and for the area of the last print
static void set_next_text(lv_obj_t* label)
{
    const char* name = view->meshes[(view->current + 1) % view->count].name;
    name = strcmp(name, "default") == 0 ? "whole bed" : strcmp(name, "kamp") == 0 ? "last print" : name;
    lv_label_set_text_fmt(label, "Show %s", name);
}

static void show_mesh()
{
    const Mesh* mesh = &view->meshes[view->current];
    char text[200];
    snprintf(text, sizeof(text), "%+.3f", mesh->highest);
    lv_label_set_text(view->highest_label, text);
    snprintf(text, sizeof(text), "%+.3f", mesh->lowest);
    lv_label_set_text(view->lowest_label, text);
    snprintf(text, sizeof(text), "Highest\n%+.3f, %s\n\nLowest\n%+.3f, %s\n\nMeasured\n%d x %d points\n%.0f x %.0f mm",
        mesh->highest, place_name(mesh, mesh->highest_at), mesh->lowest, place_name(mesh, mesh->lowest_at),
        mesh->columns, mesh->rows, mesh->max_x - mesh->min_x, mesh->max_y - mesh->min_y);
    lv_label_set_text(view->values, text);
    snprintf(text, sizeof(text), "%.3f mm", mesh->highest - mesh->lowest);
    lv_label_set_text(view->title, text);

    bool can_save = view->unsaved && strcmp(mesh->name, "default") == 0;
    lv_label_set_text(view->hint, can_save ? "New, not saved" : "Drag to turn it.");
    lv_obj_align(view->hint, LV_ALIGN_BOTTOM_LEFT, 18, can_save ? -76 : -16);
    (can_save ? lv_obj_clear_flag : lv_obj_add_flag)(view->save_button, LV_OBJ_FLAG_HIDDEN);
    draw();
}

static void click_next(lv_event_t* e)
{
    view->current = (view->current + 1) % view->count;
    set_next_text(lv_obj_get_child(lv_event_get_target(e), 0));
    show_mesh();
}

static void turn(lv_event_t* e)
{
    lv_point_t moved;
    lv_indev_get_vect(lv_indev_get_act(), &moved);

    if (moved.x != 0 || moved.y != 0)
    {
        view->yaw -= moved.x * 0.008f;
        view->pitch = LV_CLAMP(0.15f, view->pitch + moved.y * 0.006f, (float)M_PI / 2);
        draw();
    }
}

static void reset_view(lv_event_t* e)
{
    view->yaw = DEFAULT_YAW;
    view->pitch = DEFAULT_PITCH;
    draw();
}

static void on_delete(lv_event_t* e)
{
    heap_caps_free(pixels);
    heap_caps_free(view);
    pixels = NULL;
    view = NULL;
}

static lv_obj_t* add_label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color)
{
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t* add_button(lv_obj_t* parent, const char* text, int width, lv_align_t align, int x, lv_event_cb_t callback)
{
    lv_obj_t* btn = lv_btn_create(parent);
    lv_obj_set_size(btn, width, DECK_TABS_HEIGHT_PX - 10);
    lv_obj_align(btn, align, x, 0);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return btn;
}

// ---------------------------------------------------------------- leveling

#define MAX_HEAT_CHOICES 5
static int heat_choices[MAX_HEAT_CHOICES];
static int heat_count;
static int heat_index;
static lv_obj_t* heat_buttons[MAX_HEAT_CHOICES];

static bool is_idle()
{
    return get_current_printer_data()->state == PrinterStateIdle && !printer_job_is_running();
}

static void go_to_bed(lv_event_t* e)
{
    bed_view_open();
}

static void show_heat_choice()
{
    for (int i = 0; i < heat_count; i++)
    {
        bool chosen = i == heat_index;
        lv_obj_set_style_bg_color(heat_buttons[i], lv_color_hex(chosen ? JOB_PAGE_ACCENT : 0x2A333C), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(heat_buttons[i], 0), lv_color_hex(chosen ? deck_on_accent() : 0xF1F4F6), 0);
    }
}

static void click_heat(lv_event_t* e)
{
    heat_index = (int)(intptr_t)lv_event_get_user_data(e);
    show_heat_choice();
}

static void click_start(lv_event_t* e)
{
    // The state may have changed since the page was opened
    if (!is_idle() || !bed_level_start(heat_choices[heat_index]))
    {
        bed_view_open();
        return;
    }

    job_page_started();
}

static void open_level(lv_event_t* e)
{
    // "Don't heat", some usual temperatures, and the one of the Preheat button, which is chosen at first
    int preheat = deck_preheat_bed();
    heat_count = 0;

    for (int temperature : {0, 60, 80, 100})
    {
        if (preheat > (heat_count > 0 ? heat_choices[heat_count - 1] : 0) && preheat < temperature)
        {
            heat_choices[heat_count++] = preheat;
        }

        heat_choices[heat_count++] = temperature;
    }

    if (preheat > 100 && preheat <= 120)
    {
        heat_choices[heat_count++] = preheat;
    }

    heat_index = 0;
    lv_obj_t* bar = job_page_create("Level the bed", go_to_bed);
    job_page_main_button(bar, "Start leveling", click_start);
    job_page_text("Only start this when you're next to the printer", 24, JOB_PAGE_ACCENT);
    bool max4 = bed_level_kind() == BedLevelMax4;
    job_page_text(max4
        ? "- This is new for the Max 4. Stay close to Stop, or the power switch.\n"
          "- The bed is empty, and the plate is on it.\n"
          "- The nozzle is clean, without any filament hanging from it.\n"
          "- The nozzle heats to 140\xC2\xB0. It's turned off afterwards.\n"
          "- This doesn't save the mesh. You can do that afterwards."
        : "- The bed is empty, and the plate is on it.\n"
          "- The nozzle is clean: it touches the bed to find its height.\n"
          "- The nozzle gets hot, about 150 to 200\xC2\xB0. It's turned off afterwards.\n"
          "- This doesn't save the mesh. You can do that afterwards.", 66);
    job_page_text("Heat the bed first? It's turned off again afterwards.", 236, JOB_PAGE_ACCENT);

    for (int i = 0; i < heat_count; i++)
    {
        lv_obj_t* btn = lv_btn_create(lv_scr_act());
        lv_obj_set_size(btn, i == 0 ? 160 : 120, 60);
        lv_obj_set_pos(btn, i == 0 ? 40 : 212 + (i - 1) * 132, 280);
        lv_obj_add_event_cb(btn, click_heat, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_t* label = lv_label_create(btn);
        lv_label_set_text_fmt(label, i == 0 ? "Don't heat" : "%d\xC2\xB0", heat_choices[i]);
        lv_obj_center(label);
        heat_buttons[i] = btn;

        if (heat_choices[i] == preheat)
        {
            heat_index = i;
        }
    }

    job_page_text(max4 ? "Leveling may take 10 to 15 minutes, plus the time to heat up." : "Leveling takes about 5 minutes, plus the time to heat up.", 362);
    show_heat_choice();
}

static void click_save(lv_event_t* e)
{
    if (!is_idle() || !bed_level_save())
    {
        bed_view_open();
        return;
    }

    job_page_started();
}

static void open_save(lv_event_t* e)
{
    lv_obj_t* bar = job_page_create("Save the bed mesh", go_to_bed);

    if (is_idle())
    {
        job_page_main_button(bar, "Save and restart", click_save);
    }

    job_page_text(is_idle() ? "This restarts the printer's firmware" : "The printer is busy, so this isn't possible now", 40, JOB_PAGE_ACCENT);
    job_page_text("- The new mesh of the whole bed replaces the saved one.\n"
        "- The probe's calibration and the mesh of the last print are saved too: the printer can only save everything at once.\n"
        "- The printer keeps a backup of its old settings.\n"
        "- The heaters turn off, and the printer has to home again.\n\n"
        "Without saving, the new mesh is gone when the printer restarts.", 90);
}

void bed_view_tick()
{
    int result = printer_job_take_result(PrinterJobLevel);

    if (result != BedResultNone)
    {
        // Lets the screen turn off again
        check_if_screen_needs_to_be_disabled();

        // After an emergency stop, the page with the printer's error is already open
        if (get_current_printer_data()->state <= PrinterStateError)
        {
            return;
        }

        if (result == BedResultDone)
        {
            bed_view_open();
            return;
        }

        job_page_create("Level the bed", go_to_bed);
        job_page_text("The bed was not leveled", 50, JOB_PAGE_ACCENT);
        job_page_text(printer_job_message(), 110);
        return;
    }

    // The screen notices a little later that the printer is back
    if (get_current_printer_data()->state <= PrinterStateError || (result = printer_job_take_result(PrinterJobSaveMesh)) == BedResultNone)
    {
        return;
    }

    check_if_screen_needs_to_be_disabled();
    nav_buttons_setup(PANEL_PROGRESS);
    lv_create_popup_message(result == BedResultDone ? "The bed mesh is saved. Tap to close." : printer_job_message(), 15000);
}

void bed_view_open()
{
    if (printer_job_is_running())
    {
        job_page_show_running();
        return;
    }

    lv_obj_clean(lv_scr_act());
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* bar = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(bar, CYD_SCREEN_WIDTH_PX, DECK_TABS_HEIGHT_PX);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    add_button(bar, LV_SYMBOL_LEFT " Back", 150, LV_ALIGN_LEFT_MID, 12, go_back);

    lv_obj_t* area = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(area, CYD_SCREEN_WIDTH_PX, VIEW_HEIGHT);
    lv_obj_align(area, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);

    view = (View*)heap_caps_calloc(1, sizeof(View), MALLOC_CAP_SPIRAM);
    pixels = (uint16_t*)heap_caps_malloc(VIEW_WIDTH * VIEW_HEIGHT * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    lv_obj_add_event_cb(area, on_delete, LV_EVENT_DELETE, NULL);
    const char* problem = NULL;

    if (view == NULL || pixels == NULL)
    {
        problem = "Not enough memory to show the bed.";
    }
    else
    {
        freeze_request_thread();
        bool answered = load_meshes();
        bool can_level = answered && bed_level_find_kind() != BedLevelNone;
        unfreeze_request_thread();

        if (can_level)
        {
            lv_obj_t* btn = add_button(bar, "Level the bed", 200, LV_ALIGN_LEFT_MID, 174, open_level);

            if (is_idle())
            {
                lv_obj_set_style_bg_color(btn, lv_color_hex(JOB_PAGE_ACCENT), 0);
                lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(deck_on_accent()), 0);
            }
            else
            {
                lv_obj_add_state(btn, LV_STATE_DISABLED);
            }
        }

        if (!answered)
        {
            problem = "Couldn't read the bed mesh. Check that the printer is on, then try again.";
        }
        else if (view->count == 0)
        {
            problem = "The printer has no saved bed mesh yet.";
        }
    }

    if (problem != NULL)
    {
        lv_obj_center(add_label(area, problem, &deck_font_small, MUTED));
        return;
    }

    view->yaw = DEFAULT_YAW;
    view->pitch = DEFAULT_PITCH;
    view->picture.header.cf = LV_IMG_CF_TRUE_COLOR;
    view->picture.header.w = VIEW_WIDTH;
    view->picture.header.h = VIEW_HEIGHT;
    view->picture.data_size = VIEW_WIDTH * VIEW_HEIGHT * sizeof(uint16_t);
    view->picture.data = (const uint8_t*)pixels;

    lv_obj_t* touch = lv_create_empty_panel(area);
    lv_obj_set_size(touch, VIEW_WIDTH, VIEW_HEIGHT);
    lv_obj_clear_flag(touch, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(touch, turn, LV_EVENT_PRESSING, NULL);
    view->image = lv_img_create(touch);
    lv_img_set_src(view->image, &view->picture);
    view->front_label = add_label(touch, "Front", &deck_font_small, MUTED);
    view->back_label = add_label(touch, "Back", &deck_font_small, MUTED);
    view->highest_label = add_label(touch, "", &deck_font_small, 0xFFFFFF);
    view->lowest_label = add_label(touch, "", &deck_font_small, 0xFFFFFF);

    lv_obj_t* card = lv_create_empty_panel(area);
    lv_obj_set_size(card, CYD_SCREEN_WIDTH_PX - VIEW_WIDTH - 24, VIEW_HEIGHT - 24);
    lv_obj_set_pos(card, VIEW_WIDTH + 12, 12);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1D242B), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_pos(add_label(card, "Height difference", &deck_font_small, MUTED), 18, 16);
    view->title = add_label(card, "", &deck_font_mid, 0xF1F4F6);
    lv_obj_set_pos(view->title, 18, 40);
    view->values = add_label(card, "", &deck_font_small, 0xF1F4F6);
    lv_obj_set_pos(view->values, 18, 92);
    view->hint = add_label(card, "", &deck_font_small, JOB_PAGE_ACCENT);
    view->save_button = add_button(card, "Save", 184, LV_ALIGN_BOTTOM_MID, 0, open_save);
    lv_obj_set_y(view->save_button, -12);

    add_button(bar, "Reset view", 160, LV_ALIGN_RIGHT_MID, -12, reset_view);

    if (view->count > 1)
    {
        lv_obj_t* btn = add_button(bar, "", 200, LV_ALIGN_RIGHT_MID, -184, click_next);
        set_next_text(lv_obj_get_child(btn, 0));
    }

    show_mesh();
}
#endif
