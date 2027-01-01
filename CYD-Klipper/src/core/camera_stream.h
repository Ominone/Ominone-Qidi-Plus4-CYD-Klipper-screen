#pragma once
#ifdef CYD_SCREEN_CAMERA
#include <stdint.h>

// Area the camera picture is scaled down to fit in
#define CAMERA_MAX_WIDTH CYD_SCREEN_WIDTH_PX
#define CAMERA_MAX_HEIGHT (CYD_SCREEN_HEIGHT_PX - CYD_SCREEN_MIN_BUTTON_HEIGHT_PX)

typedef struct {
    uint16_t* pixels; // RGB565
    uint16_t width;
    uint16_t height;
} CameraFrame;

// Starts fetching pictures from the camera of the given printer, scaled down to fit the given size. Returns false if out of memory
bool camera_stream_start(const char* host, int max_width, int max_height);
void camera_stream_stop();
// Returns true if a new frame arrived. The frame stays valid until the next time this returns true.
// Only call from the UI thread
bool camera_stream_get_frame(CameraFrame* frame);
// Milliseconds since the last received picture, or since starting if there was none
unsigned long camera_stream_age_ms();
// An old picture looks just like a live one, so it must be marked
bool camera_stream_is_old();
// Turns off Wi-Fi power saving for other large downloads, while the camera is stopped
void camera_stream_keep_wifi_fast(bool fast);
// Decodes a jpeg, scaled down to fit the given size (at most the camera area). Pixels must be 16 byte aligned
bool camera_decode(uint8_t* jpeg, int length, CameraFrame* frame, int max_width, int max_height);
#endif
