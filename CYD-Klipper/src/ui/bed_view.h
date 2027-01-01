#pragma once
#ifdef CYD_DECK_UI
// The saved bed meshes as a 3D wireframe that can be turned
void bed_view_open();
// Call regularly. Opens the new mesh when leveling is done
void bed_view_tick();
#endif
