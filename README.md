# Klipper screen for the CrowPanel Advance 7"

A wireless touch screen for a QIDI Plus4, on an Elecrow CrowPanel Advance 7" (ESP32-S3, 800x480).

**This is a modified version of [CYD-Klipper](https://github.com/suchmememanyskill/CYD-Klipper)** by suchmememanyskill and
contributors. It is not made or supported by them, so please don't report problems with this version there.
Their original front page is in [README-CYD-Klipper.md](README-CYD-Klipper.md).

![Home page](readme/crowpanel/home.png)

## What it does
- Camera picture, temperatures, progress and finish time
- Two preheat buttons, which turn off by themselves if no print starts
- All files, with print time, material, weight and a picture
- Part, auxiliary and chamber fans, speed, flow and Z offset
- Alerts when a print is done, fails or pauses, with quiet hours
- Shake&Tune tests and their graphs
- Bed mesh in 3D, bed leveling, and help with the bed screws

## Install it
**[Download and instructions](install/README.md)**. You only need a USB cable and Chrome or Edge.

## All the pages
Taken with a pretend printer, so the numbers and file names are examples.

<table>
<tr>
<td align="center"><img src="readme/crowpanel/home-printing.png" alt="While printing" width="400"><br>While printing</td>
<td align="center"><img src="readme/crowpanel/heat.png" alt="Heat" width="400"><br>Heat</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/move.png" alt="Move" width="400"><br>Move</td>
<td align="center"><img src="readme/crowpanel/tune.png" alt="Tune, while printing" width="400"><br>Tune, while printing</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/files.png" alt="Files" width="400"><br>Files</td>
<td align="center"><img src="readme/crowpanel/macros.png" alt="Macros" width="400"><br>Macros</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/settings.png" alt="Settings" width="400"><br>Settings</td>
<td align="center"><img src="readme/crowpanel/alerts.png" alt="Alerts" width="400"><br>Alerts</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/print-done.png" alt="When a print is done" width="400"><br>When a print is done</td>
<td align="center"><img src="readme/crowpanel/bed-mesh.png" alt="Bed mesh" width="400"><br>Bed mesh</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/bed-screws.png" alt="Bed screws" width="400"><br>Bed screws</td>
<td align="center"><img src="readme/crowpanel/shake-tune.png" alt="Shake&amp;Tune tests" width="400"><br>Shake&amp;Tune tests</td>
</tr>
<tr>
<td align="center"><img src="readme/crowpanel/shake-tune-graph.png" alt="A Shake&amp;Tune graph" width="400"><br>A Shake&amp;Tune graph</td>
</tr>
</table>

## What it works with
| | |
|---|---|
| Screen | Elecrow CrowPanel Advance 7.0", hardware V1.3 to V1.5. Other screens don't have these pages |
| QIDI Plus4 | Used and tested, with a Beacon probe |
| QIDI Max 4 | Written from QIDI's published settings. **Never tested on a real one** |
| Other Klipper printers | May work, not tested |

The bed leveling, bed screws and Shake&Tune pages need matching macros on the printer, and stay hidden without them.

## Be careful
This screen can heat and move a printer. Try every button while you stand next to it, and don't use the screen as your only
safety check: it can lose its connection. It comes without any warranty.

## Building it yourself
Only needed if you want to change something.

On Windows: Git, arduino-cli, the esp32 core 3.0.2, and the libraries ArduinoJson 7, PubSubClient and LovyanGFX. Then run
`CYD-Klipper\tools\build.ps1`. The core's esp32s3 libraries have to be replaced by the `ESP32S3_120M` folder from
[Elecrow's repository](https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480),
or the picture glitches while the camera is on.

[CYD-Klipper/CLAUDE.md](CYD-Klipper/CLAUDE.md) explains how everything works.

## License
GPL-3.0, like CYD-Klipper. See [LICENSE](LICENSE). Modified since December 2026.
