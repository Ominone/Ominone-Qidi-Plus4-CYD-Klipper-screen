# Install it on the screen

You don't need Arduino or any other program, only a web browser.

**Download:** [klipper-screen-crowpanel7.bin](https://github.com/Ominone/Ominone-Qidi-Plus4-CYD-Klipper-screen/raw/main/install/klipper-screen-crowpanel7.bin) (version 1.0)

> **Only for the Elecrow CrowPanel Advance 7.0" (ESP32-S3, 800x480), hardware V1.3, V1.4 or V1.5.**
> It does not work on other screens.

## What you need
- The screen, and a USB data cable (some cables only charge)
- A computer with Chrome or Edge
- 2.4 GHz Wi-Fi, on the same network as the printer
- A printer with Klipper and Moonraker. So far this is only tested on a QIDI Plus4

## 1. Put the program on the screen
This replaces the program on the screen and erases its settings. The same goes for a newer version: you then enter your
Wi-Fi and printer again.

1. Plug the screen into the computer.
2. Open <https://espressif.github.io/esptool-js/> in Chrome or Edge.
3. In the **Program** part, choose baud rate **460800**, click **Connect**, and pick the USB serial port (often "CH340").
4. Set **Flash Address** to `0x0`
5. Choose the file you downloaded, and click **Program**.
6. When it says it is done, unplug the screen and plug it in again.

- **It won't connect?** Hold the BOOT button, tap RESET, let go of BOOT, and try again.
- **No port in the list?** Try another cable first, then install the CH340 driver.

## 2. Connect it to your printer
1. Choose your Wi-Fi and enter its password.
2. Choose **Klipper over Wi-Fi**.
3. Enter the printer's address. You can find it in the network settings on the printer, and it looks like `192.168.1.50`.
   Port `7125` is already filled in.
4. Leave the API key empty and tap **Connect**. If it asks for the key, copy it from Fluidd's settings (Authentication).
5. In **Settings**, choose your time zone under **Clock**. It starts on US Eastern.

## 3. Check it before you rely on it
Stand next to the printer, with nothing printing:

- [ ] The temperatures match the printer's own screen
- [ ] **Preheat** raises the bed and chamber targets, and **Cooldown** sets the nozzle, bed and chamber to 0
- [ ] **Home** and small moves go the right way
- [ ] **Stop now** on the Move page switches off the motors and heaters. It is an emergency stop and needs two taps.
      Then tap **Restart firmware**
- [ ] On a small print: **Pause**, **Resume**, **Stop** and the fans on the Tune page

Switching the screen off does not stop the printer or its heaters. Don't use it as your only safety check: it can lose its
connection. It comes without any warranty.

## License
GPL-3.0. The source code of this program is in this repository.
