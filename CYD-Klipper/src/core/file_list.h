#pragma once
#ifdef CYD_DECK_UI
#include <Arduino.h>
#include <atomic>

// One page of the printer's files, newest first. What the slicer says about them is added in the background
#define FILES_PER_PAGE 20

typedef struct {
    char* path;
    char* picture;        // Path of a picture, NULL if there is none
    char material[20];
    int seconds;          // 0 if unknown
    float grams;
    std::atomic<bool> ready; // The fields above are filled in, if they are known
} FileEntry;

struct FilePage {
    std::atomic<int> users{1};
    std::atomic<bool> cancelled{false};
    std::atomic<unsigned int> version{0}; // Changes when more is known
    bool success = false;
    int count = 0;
    int page = 0;
    int total = 0;
    FileEntry entries[FILES_PER_PAGE] = {};
};

// Never NULL. Release it when done
FilePage* file_page_open(int page);
void file_page_release(FilePage* page);
#endif
