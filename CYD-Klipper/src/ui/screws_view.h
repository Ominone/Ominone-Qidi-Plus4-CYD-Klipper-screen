#pragma once
#ifdef CYD_DECK_UI
// The bed from above, with the height next to each of its four adjustment screws
void screws_view_open();
// Call regularly. Shows new heights as soon as they are there
void screws_view_tick();
#endif
