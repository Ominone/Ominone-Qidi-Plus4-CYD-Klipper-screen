#pragma once

// The demo mode shows everything without a printer. It is not part of this version, see demo.cpp
bool demo_is_on();
// Whether the files of the demo are on this board
bool demo_is_available();
// Reads the switch. Call before anything else
void demo_load();
// Replaces the Wi-Fi and printer settings in memory
void demo_apply_config();
void demo_start_server();
// Saves the switch and restarts the screen
void demo_switch(bool on);
// The mark on top of every page
void demo_show_mark();
