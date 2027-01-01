#pragma once
#ifdef CYD_DECK_UI
// Measures the bed next to its four adjustment screws, with the printer's own macros: SCREW_ADJUST_START finds Z=0 in the
// middle of the bed, and SBL, SBR, SFL and SFR each measure one corner. Needs a Beacon probe. Never changes or saves anything
enum BedScrew { BedScrewBackLeft, BedScrewBackRight, BedScrewFrontLeft, BedScrewFrontRight, BED_SCREW_COUNT };

enum ScrewsResult {
    ScrewsResultNone,
    ScrewsResultDone,
    ScrewsResultFailed, // See printer_job_message()
};

// Asks the printer whether it has the macros
bool bed_screws_available();
// Finds Z=0 again. Forgets all heights
bool bed_screws_start();
// One corner, or all of them with BED_SCREW_COUNT
bool bed_screws_measure(int screw);
// Whether Z=0 was found, so that measuring makes sense
bool bed_screws_ready();
// The corner that is being measured now, or -1
int bed_screws_measuring();
// False if this corner isn't measured yet. In 1/100 mm compared with the middle of the bed, positive is high
bool bed_screws_height(int screw, int* height);
// How far one turn of a screw moves the bed in mm, or 0 if unknown
float bed_screws_pitch();
// Call regularly. Forgets everything when something else may have moved Z=0, like a print
void bed_screws_check();
// Changes whenever something above does
unsigned int bed_screws_version();
#endif
