#pragma once
#ifdef CYD_SCREEN_CAMERA
#include <stdint.h>

// Finds the graphs that Shake&Tune saved on the printer, and loads one of them scaled down to two sizes.
// They are large (up to 2250x1050) and have no small version, so they are scaled while downloading
typedef struct {
    char path[112]; // Below the printer's config folder
    char title[32];
    char date[24];
    char stamp[16]; // 20261220_193547, for sorting
} GraphFile;

typedef struct {
    uint16_t* pixels; // RGB565, NULL if there wasn't enough memory
    int width;
    int height;
} GraphPicture;

enum GraphState {
    GraphStateLoading,
    GraphStateReady,
    GraphStateFailed,
};

struct GraphJob;

// Newest first. Returns the number of graphs, or -1 if the printer didn't answer
int graph_list(GraphFile* files, int max);

// Starts loading in the background. Returns NULL if out of memory. Release the job when done, also while it's loading
GraphJob* graph_load(const char* path, int max_width, int max_height);
// The same for a picture of a print file. Path below the folder of the files. Transparent parts get the given color
GraphJob* file_picture_load(const char* path, int max_width, int max_height, uint32_t background);
void graph_release(GraphJob* job);
GraphState graph_state(GraphJob* job);
int graph_progress(GraphJob* job); // In percent
const char* graph_error(GraphJob* job);
// Only valid once the state is ready, until the job is released
const GraphPicture* graph_whole(GraphJob* job);  // Fits in the given size
const GraphPicture* graph_zoomed(GraphJob* job); // Large enough to read the text
#endif
