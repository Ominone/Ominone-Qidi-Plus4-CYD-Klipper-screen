#pragma once
// Adapted from https://github.com/xperiments-in/xtouch/blob/main/src/devices/2.8/screen.h

void screen_setBrightness(unsigned char brightness);
void screen_setup();
void set_invert_display();
// Only on boards with a buzzer. They return right away, and the sound plays in the background
void buzzer_chime();
void buzzer_alarm(); // For a failed print
