# StickyHue — SeeedStudio reTerminal Sticky Firmware

Sleek dark-mode Philips Hue ePaper remote firmware engineered specifically for the **SeeedStudio reTerminal Sticky (ESP32-S3R8, 3.97" 800×480 ePaper)**.

## Key Features
- **Nocturnal Dark-Mode ePaper UI**: Inverted true-black pigment background minimizes glare in dark rooms.
- **Native GT911 Capacitive Touch Driver**: Direct I2C0 driver with GPIO 42 power rail sequencing, automatic `0x5D` / `0x14` address detection, `0x814E` status clearing, and Serial orientation tuning (`touch rot 0..7`).
- **Physical Side Buttons**:
  - **Top Button (GPIO 4)**: Always **Wake / Sleep** — hold continuously for **2 seconds** to toggle deep sleep or wake.
  - **Volume Up / Down (GPIO 5 / GPIO 6)**: Dimmer **+ / -** buttons for the active room whenever a room is selected.
- **Sleep Display Status**: Displays **"Sleeping...zzz"** on the ePaper screen while in ultra-low-power deep sleep.
- **Pre-Keypress Authoritative HTTPS Sync**: Every keypress executes `GET /api/<key>/groups/<id>` over TLS before sending a `PUT` command, eliminating out-of-sync toggles.
- **E-Ink Ghosting Protection**: Fast partial refreshes automatically escalate to a full black/white inversion scrub every **6** partial updates, with ePaper power rail gating (`GPIO 47`) before sleep.

## Build & Flash (PlatformIO)
1. Unzip `sticky-hue-firmware.zip` and open the folder in **VS Code + PlatformIO**.
2. Verify your Wi-Fi credentials and Hue Bridge settings in `include/hue_config.h` (or configure on-device via the **Bridge Setup** screen).
3. Connect the reTerminal Sticky via USB-C and run:
   ```bash
   pio run -t upload
   pio device monitor
   ```

## Serial Diagnostics (115200 baud)
- `touch diag` — prints GT911 I2C address, resolution, and interrupt pin status
- `touch rot 0..7` — adjusts and saves touch axis rotation/mirroring to NVS
- `timeout <sec>` — changes auto-sleep timeout (`timeout 0` keeps awake for testing)
- `sleep` — immediately enters deep sleep (`Sleeping...zzz`)

## Obtaining a Local Hue API Key
1. Press the physical circular Link button on top of your Philips Hue Bridge.
2. Within 30 seconds, run:
   ```bash
   curl -k -X POST https://192.168.4.43/api -H "Content-Type: application/json" -d '{"devicetype":"stickyhue#esp32s3"}'
   ```
3. Copy the returned `username` string into the StickyHue Setup screen or `include/hue_config.h`.
