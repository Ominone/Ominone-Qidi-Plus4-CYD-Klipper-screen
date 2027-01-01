# CrowPanel remote screen for a Qidi Plus4

Fork of CYD-Klipper (GPL-3.0) for one device: an Elecrow CrowPanel Advance 7.0", model DIS02170A, hardware V1.5
(ESP32-S3-WROOM-1-N16R8, 800x480 RGB panel). It's a wireless remote for a Qidi Plus4 on stock firmware.

The owner's goal: a dedicated screen for a printer in another room. Switch it on, see at a glance that a
print hasn't failed, switch it off. Also preheat the bed and chamber. It will run on a battery (LiPo, JST-PH) with an
inline switch. They approved the look: dark cards, tabs along the bottom, and a color per kind of control (defined at the top of
deck_ui.cpp). Red is only for heating, stopping and warnings; yellow on the Tune page means changed. The accent color is a
setting: use C_ACCENT or deck_accent(), never a fixed color.

## Build, flash, monitor

PlatformIO's espressif32@6.4.0 (core 2.x) can no longer build this board: the display needs bounce buffers, which need
Arduino core 3.x. tools\build.ps1 uses arduino-cli with core 3.0.2 and Elecrow's 120 MHz PSRAM libraries, in
%USERPROFILE%\arduino-crowpanel (-StockCore uses the normal core at 80 MHz instead):

    tools\build.ps1
    tools\build.ps1 -Upload -Port COM48
    tools\build.ps1 -Define PANEL_PCLK_HZ=14000000

It copies the sources to %USERPROFILE%\arduino-klipper and builds there. Always edit the files here, not the copy.
The first build takes about 5 minutes. ArduinoJson 7, PubSubClient and LovyanGFX come from the Arduino library folder.

A normal upload keeps the saved Wi-Fi and printer settings. Close the monitor and any browser flasher before uploading,
only one program can use the port. If it won't connect: hold BOOT, tap RESET, release BOOT.

## Status (28 December 2026)

- Works on the real board: it starts, shows the interface, finds the touch controller and connects to Wi-Fi.
- **Flicker:** LovyanGFX fed the panel straight from PSRAM. Replaced by the ESP-IDF RGB driver with bounce buffers in
  internal RAM (20 lines, one frame buffer, 16 MHz). That fixed the setup page, but it glitched again with the printer
  and camera connected. The 120 MHz PSRAM build (28 December) fixed that too, confirmed by the owner.
- Sometimes the Wi-Fi is "connected" with a strong signal but nothing gets through, mostly right after a restart. The
  screen then pings the router, and joins the Wi-Fi again if there is no answer (check_network in data_setup.cpp). Seen
  working on a real dropout. Cause not proven; maybe the router still holds the session from before the restart.
- Moonraker freezes for about 25 seconds when a print starts. The screen then keeps its page, with a red "Printer busy"
  note after 5 seconds, and only shows the reconnecting page after 45. Without any connection it still does after 5 failed
  tries. Test both with -Define TEST_PRINTER_FAILURES=1.
- The Tune page (while printing) has the part, auxiliary (M106 P2) and chamber fan (M106 P3) in one row, if the printer
  has them. On the Max 4, M106 P3 with a speed also turns the chamber heater off.
- Not yet confirmed on real hardware: preheat, cooldown, movement, stop. (Printer connection and camera work.)

### If it still flickers, one change per flash

1. PANEL_PCLK_HZ 14000000. Never below 14 MHz: the panel then shows its built-in color test.
2. See if it stops with the camera off (open another tab), to separate it from Wi-Fi and decoding load.
3. PANEL_BOUNCE_LINES 40 (must divide 480). Costs 64 KB more internal RAM, so check the free RAM in the startup log.

Elecrow reference: github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480,
folder example/V1.3_and_V1.4_and_V1.5

## Hardware facts

- I2C on SDA 15, SCL 16. GT911 touch at 0x5D, its INT pin is GPIO1.
- A small microcontroller at 0x30 controls the backlight (0 = brightest, 244 = dimmest, 245 = off) and resets touch
  (250). It can start later than the ESP32, so keep retrying.
- Drawing goes to a hidden second picture in PSRAM (768 KB), shown when complete (begin_frame, show_frame in the driver). Drawing on the visible one made pages ripple while scrolling.
- LovyanGFX is only used for touch and I2C. Its touch object must live in zeroed static memory (see the driver).
- The board has a TP4059 charger, about 500 mA. No power switch. The battery voltage is not wired to any ESP32 or controller pin (V1.3 to V1.5 schematics), so a battery gauge needs extra hardware, such as a MAX17048 on the I2C socket.
- Buzzer: 246 = on, 247 = off, sent to 0x30. One pitch, no volume. buzzer_chime() blocks for 1.5 s.
- Preheat chime: preheat_chime_tick() in deck_ui.cpp. Counts only while the targets match one of the two Preheat buttons and nothing prints.

## Printer facts (from Qidi's published Plus4 config and community wiki)

- Moonraker on port 7125. Fluidd is on 10088, which is not the port to use here.
- Camera: http://PRINTER:8080/?action=snapshot, 1280x720 at 15 fps (webcam.txt asks for 1080x720, which the camera rounds).
  The screen shows about 4.7 pictures per second; decoding (about 190 ms each) is the limit.
- Part cooling fan is `fan_generic cooling_fan`. Chamber is `heater_generic chamber`, set with M141, 45 to 65 or 0.
- The printer's own idle timeout is 12 hours, so preheat stays on when this screen is switched off.
- Don't suggest updating Klipper or Moonraker on the printer, it breaks Qidi's built-in screen.

## Where things are

- src/ui/deck/: the interface (deck_ui.cpp), icons and fonts. Enabled by CYD_DECK_UI in the board file.
- Tune is create_tune() in deck_ui.cpp. It uses name, set_value and step of PrinterUiPanel, and falls back to stats_panel.cpp for printers without them. Settings is settings_panel.cpp, built from the deck_settings_* rows.
- src/core/camera_stream.cpp: fetches and decodes camera pictures in its own task. src/ui/camera_view.cpp: full screen.
- src/core/graph_loader.cpp: lists and loads Shake&Tune graphs. Streams the PNG and scales it to two sizes, because the full picture doesn't fit in memory. src/ui/graph_view.cpp shows them, opened from Macros.
- src/core/shake_test.cpp: runs a Shake&Tune test and waits for its graph. The printer reports "standby" during a test, so check shake_test_is_running() before allowing anything that moves or heats. `#define TEST_SHAKE_SCRIPT` tries it without moving the printer.
  Prints leave max_accel_to_decel low, which makes the shaking far too weak (seen 2026-12-28), so it is set to the configured value during a test.
- src/core/klipper/: printer communication, with the chamber and fan additions.
- boards/esp32-CROWPANEL-ADV-70.json: board settings and feature flags.
- lib/esp_new_jpeg/: Espressif's precompiled JPEG decoder.

## Rules to keep

- Stop needs two taps. Preheat, Cooldown, filament and jogging are blocked while printing.
- Cooldown must include the chamber (M141 S0).
- Shake&Tune tests need a second tap on the page with the reminders, and never change the shaper settings.
- An old camera picture must always be marked as not live.
- When testing heaters or movement on the real printer, ask the owner first and make sure they're next to it.

## Ideas that were discussed but not built

- Bed leveling from the screen (src/core/bed_level.cpp, pages in src/ui/bed_view.cpp): runs G32, G29, G31, optionally heats first, always turns the nozzle off after it, and never saves by itself. Saving is a separate page and uses SAVE_CONFIG, which restarts the firmware. Long jobs share src/core/printer_job.cpp; use printer_job_is_running() to block other commands. For a dry run define TEST_LEVEL_SCRIPT, but its failure path still sends M140 S0, M104 S0 and G31: check that nobody is using the heaters.
- Battery level warning.

## Leveling on a QIDI Max 4

bed_level.cpp has two kinds, found by the macros the printer has: BedLevelBeacon (Plus4 with Beacon: needs _FIND_Z_EQUALS_ZERO) and BedLevelMax4 (stock Max 4: _km_globals, M4029 and M1004). Any other printer gets no leveling button, only the wireframe.

The Max 4 kind was written from github.com/QIDITECH/QIDI_MAX4 (January 2027) and has NOT run on a real Max 4 yet. Its steps are those of QIDI's M4029: nozzle at 140, home, Z_TILT_ADJUST, home, BED_MESH_CALIBRATE PROFILE=default. Left out on purpose: cleaning the nozzle, cutting the filament, clearing the Z offset and saving. Don't use G29 there: with a saved mesh it only loads that, without one it measures and saves by itself (SAVE_CONFIG_QD). G31 and G32 only set whether a print measures its own area first. To rehearse it, let the demo's objects/list answer with those three macros.

## Demo mode

Not part of this version. `src/demo/demo.cpp` only has empty functions, so its options stay hidden.

## Bed screws

Macros > Bed screws (src/core/bed_screws.cpp, page in src/ui/screws_view.cpp) is only shown if the printer has the owner's macros SCREW_ADJUST_START, SFL, SFR, SBL and SBR, which need a Beacon probe. The start macro finds Z=0 in the middle of the bed with a hot nozzle. Each of the others measures one corner, and the height is then read from Klipper's `beacon` object: last_z_result, in mm compared with Z=0, positive is high. The heights are only kept on the screen, and are forgotten after a print, another job, or when the printer isn't homed anymore.

The turn amount is the pitch of screw_thread in [screws_tilt_adjust] times 0.6: on the real printer, half a turn of the front right M4 screw moved the bed 0.21 mm. An earlier turn the other way moved it much less, so it is only a rough guide. Seen from below, clockwise lowers a corner and counterclockwise raises it (both measured). In the owner's config, screw2 of [screws_tilt_adjust] has the position of screw1: these macros don't use it, but SCREWS_TILT_CALCULATE does.

## Commands, alerts and Wi-Fi (2027-01-01)

- **Commands never wait in the interface.** `core/printer_commands.cpp` has a queue and its own task. Moonraker only answers
  a gcode when it is done, so up to 5 requests stay open. Taps older than 5 s are dropped. Refused commands show Klipper's
  reason, which is in the HTTP status line.
- **Emergency stop has its own task** and tries POST, GET, then M112, up to 4 rounds. If nothing confirms it, the screen says so.
  Never wait for an answer with `readStringUntil` alone: it keeps the core busy, and the watchdog restarts the board after 5 s.
- **Failed prints:** print_stats "error" means idle + `print_failed`, not printing.
- **While paused,** Home and Motors off are blocked on the Move page.
- **Alerts** (`ui/alerts.cpp`): done, failed, paused. Quiet hours (default 9 PM to 7 AM) silence done and paused, never failed.
  "All alerts" off turns everything off, including the preheat chime. Pausing or stopping on this screen gives no alert.
- **Preheat turns off by itself** (default 1 hour) if it was started on this screen, nobody changed it and no print started.
  It only works while the screen is on and connected.
- **Clock** (`core/clock.cpp`): internet time, or else the Date header of Moonraker. The Plus4's own clock is in UTC.
- **Files** (`core/file_list.cpp`): pages of 20, details loaded in the background. LVGL has only 64 KB, so print pictures are
  decoded by `graph_loader` and not by LVGL.
- **Wi-Fi:** a home can have several access points with one name. The screen must scan all channels and take the strongest;
  it used to take the first one found, which caused the dropouts. With a weak signal it looks for a stronger one every 5 minutes.
- No check for updates of the original CYD-Klipper at startup.
- **Test errors only on the demo printer.** An invalid command sent to the real one shows up on its own screen.
