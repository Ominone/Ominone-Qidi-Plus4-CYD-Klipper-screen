#pragma once
#ifdef CYD_DECK_UI
enum BedResult {
    BedResultNone,
    BedResultDone,
    BedResultFailed, // See printer_job_message()
};

enum BedLevelKind {
    BedLevelNone,   // Not possible
    BedLevelBeacon, // QIDI Plus4 with a Beacon probe and its macros
    BedLevelMax4,   // QIDI Max 4 with its own software. Written from QIDI's published files
};

// Asks the printer
BedLevelKind bed_level_find_kind();
// The last answer
BedLevelKind bed_level_kind();
// Levels and measures the whole bed with the printer's own macros. Turns the nozzle off afterwards, and the bed too if it was
// heated for this. Never saves the mesh: that's bed_level_save()
bool bed_level_start(int bed_temperature); // 0 leaves the bed's heater alone
int bed_level_temperature();
// Writes the measured mesh to the printer's config, which restarts its firmware
bool bed_level_save();
#endif
