#include "conf/global_config.h"
#include "core/screen_driver.h"
#include "ui/wifi_setup.h"
#include "ui/ip_setup.h"
#include "ui/serial/serial_console.h"
#include "lvgl.h"
#include "core/data_setup.h"
#include "ui/main_ui.h"
#include "ui/nav_buttons.h"
#include <Esp.h>
#include "core/lv_setup.h"
#include "ui/ota_setup.h"
#include "demo/demo.h"
#include "core/clock.h"

void setup() {
    Serial.begin(115200);
    serial_console::greet();
    demo_load();
    load_global_config();
    clock_load();
    screen_setup();
    lv_setup();
    Serial.println("Screen init done");
    
    if (demo_is_on())
    {
        demo_start_server();
    }
    else
    {
        wifi_init();
#ifndef CYD_DECK_UI // The updates of the original project don't fit this version
        ota_init();
#endif
        clock_start();
    }

    ip_init();
    data_setup();

    nav_style_setup();
    main_ui_setup();

    if (demo_is_on())
    {
        demo_show_mark();
    }
}

void loop(){
    wifi_ok();
    data_loop();
    lv_handler();
    serial_console::run();

    if (is_ready_for_ota_update())
    {
        ota_do_update();
    }
}