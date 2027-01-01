#pragma once
#ifdef CYD_SCREEN_CAMERA

// Runs a Shake&Tune test on the printer and waits for its graph. See printer_job.h
enum ShakeTest {
    ShakeTestBelts,
    ShakeTestShaperX,
    ShakeTestShaperY,
    ShakeTestShaperBoth,
    ShakeTestCount,
};

enum ShakeResult {
    ShakeResultNone,    // Nothing finished since the last call
    ShakeResultGraph,   // There is a new graph, it's the first one of graph_list()
    ShakeResultFailed,  // See printer_job_message()
};

const char* shake_test_name(ShakeTest test);
const char* shake_test_duration(ShakeTest test);
// Whether the printer has Shake&Tune
bool shake_test_available();
bool shake_test_start(ShakeTest test);
ShakeTest shake_test_current();
// Returns the result once
ShakeResult shake_test_take_result();
#endif
