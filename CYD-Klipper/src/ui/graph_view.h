#pragma once
#if defined(CYD_SCREEN_CAMERA) && defined(CYD_DECK_UI)
// Shake&Tune's tests and graphs. The tests only measure, they never change the printer's settings.
// Shows the running test instead, if there is one
void graph_list_open();
// Call regularly. Opens the new graph when a test is done
void graph_view_tick();
#endif
