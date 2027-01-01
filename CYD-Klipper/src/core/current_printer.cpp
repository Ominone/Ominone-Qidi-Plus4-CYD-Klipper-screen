#include "current_printer.h"
#include "semaphore.h"
#include "../ui/alerts.h"

// Waiting for a running request could take a second or more, so only do that for printers that send commands directly
static void begin_command()
{
    if (!get_current_printer()->queues_commands) freeze_request_thread();
}

static void end_command()
{
    if (!get_current_printer()->queues_commands) unfreeze_request_thread();
}

bool current_printer_move_printer(const char* axis, float amount, bool relative) 
{
    begin_command();
    bool result = get_current_printer()->move_printer(axis, amount, relative);
    end_command();
    return result;
}

bool current_printer_execute_feature(PrinterFeatures feature) 
{
    begin_command();
#ifdef CYD_DECK_UI
    alerts_note_command(feature);
#endif
    bool result = get_current_printer()->execute_feature(feature);
    end_command();
    return result;
}

Macros current_printer_get_macros() 
{
    freeze_request_thread();
    Macros macros = get_current_printer()->get_macros();
    unfreeze_request_thread();
    return macros;
}

int current_printer_get_macros_count() 
{
    freeze_request_thread();
    int count = get_current_printer()->get_macros_count();
    unfreeze_request_thread();
    return count;
}

bool current_printer_execute_macro(const char* macro) 
{
    begin_command();
    bool result = get_current_printer()->execute_macro(macro);
    end_command();
    return result;
}

PowerDevices current_printer_get_power_devices() 
{
    freeze_request_thread();
    PowerDevices power_devices = get_current_printer()->get_power_devices();
    unfreeze_request_thread();
    return power_devices;
}

int current_printer_get_power_devices_count() 
{
    freeze_request_thread();
    int count = get_current_printer()->get_power_devices_count();
    unfreeze_request_thread();
    return count;
}

bool current_printer_set_power_device_state(const char* device_name, bool state) 
{
    freeze_request_thread();
    bool result = get_current_printer()->set_power_device_state(device_name, state);
    unfreeze_request_thread();
    return result;
}

Files current_printer_get_files() 
{   
    freeze_request_thread();
    Files files = get_current_printer()->get_files();
    unfreeze_request_thread();
    return files;
}

bool current_printer_start_file(const char* filename) 
{
    begin_command();
    bool result = get_current_printer()->start_file(filename);
    end_command();
    return result;
}

Thumbnail current_printer_get_32_32_png_image_thumbnail(const char* gcode_filename) 
{
    freeze_request_thread();
    Thumbnail thumbnail = get_current_printer()->get_32_32_png_image_thumbnail(gcode_filename);
    unfreeze_request_thread();
    return thumbnail;
}

bool current_printer_set_target_temperature(PrinterTemperatureDevice device, unsigned int temperature) 
{
    begin_command();
    bool result = get_current_printer()->set_target_temperature(device, temperature);
    end_command();
    return result;
}

