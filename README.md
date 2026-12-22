# Water Pendant

*AI-assisted writing of README for clear communication, verified by yours truly*

**A wearable water tracker built around the ESP32-S3, from physical input to cloud statistics.**

Water Pendant explores a simple interaction for recording water intake throughout the day. Press one button to log one liter, or hold the second button to undo the latest entry. The firmware saves each event in flash before attempting to synchronize it over Wi-Fi. A web dashboard displays daily totals and a seven-day history.

The project connects embedded C++, GPIO input, FreeRTOS tasks, persistent storage, power management, and an HTTPS API backed by PostgreSQL.

## Architecture

```mermaid
flowchart LR
    Buttons[Two physical buttons] --> Firmware[ESP32-S3 firmware]
    Firmware --> LED[LED feedback]
    Firmware --> Flash[Persistent event queue]
    Flash --> Sync[FreeRTOS sync task]
    Sync -->|Wi-Fi + HTTPS| API[Vercel API]
    API --> Database[(PostgreSQL)]
    Database --> API
    API --> Dashboard[Daily statistics dashboard]
```

## Engineering highlights

| Area | Implementation |
| --- | --- |
| Physical interface | Active-low GPIO inputs with software debounce, a long-press undo action, and distinct LED patterns. |
| Persistent logging | An event queue stored through the ESP32 Preferences API, with room for 95 pending add events and a reserved slot for undo. |
| Concurrency | A separate FreeRTOS task handles networking while the main loop processes input and feedback. An atomic state coordinates completion. |
| Power management | GPIO wake-up for button input and timer wake-up for retries and periodic clock synchronization. The device enters deep sleep when idle. |
| Network recovery | Batches of up to 32 events, bounded connection timeouts, and a configurable retry interval after failed synchronization. |
| Reliable ingestion | UUID event identifiers and a PostgreSQL primary key make repeated uploads idempotent. Local events are removed after the expected server acknowledgement. |
| Corrections | Undo is recorded as a separate event referencing the original entry, so it remains effective across synchronization and retries. |
| Transport and access | HTTPS with root-certificate verification and separate bearer tokens for device writes and dashboard reads. |
| Time handling | SNTP clock setup, daily aggregation in Europe/Stockholm, and a separate count for entries created before a valid clock was available. |

## Prototype status

The firmware compiled successfully for **Seeed Studio XIAO ESP32-S3** with **Arduino ESP32 core 3.3.13**. Local checks exercised API authentication, input validation, duplicate uploads, undo handling, Stockholm day boundaries, and dashboard rendering logic.

Physical button wake-up, power consumption, battery runtime, and radio performance in an enclosure still require hardware testing. The current repository provides firmware and web application source, a wiring guide, and setup instructions. Enclosure design and validation for continuous wear remain future work.

## Hardware

| Component | Purpose |
| --- | --- |
| Seeed Studio XIAO ESP32-S3 with its antenna | Microcontroller, Wi-Fi, USB programming, and battery connection. |
| Two normally open momentary push buttons | Add one liter and undo the latest entry. |
| Two 47 kΩ resistors | External pull-ups for the button inputs. |
| Green LED and 330 Ω resistor | Immediate feedback after a local save. |
| USB-C data cable and breadboard | Initial firmware and wiring tests. |
| Protected 1S LiPo battery | Battery-powered testing after USB validation. |

### Wiring

| XIAO pin | Connection |
| --- | --- |
| D0 / GPIO1 | Add button to GND, with a 47 kΩ pull-up to 3V3. |
| D1 / GPIO2 | Undo button to GND, with a 47 kΩ pull-up to 3V3. |
| D3 / GPIO4 | LED anode through 330 Ω. LED cathode to GND. |
| BAT+ / BAT− | Positive and negative battery terminals respectively. |

Start on USB power and attach the supplied antenna before testing Wi-Fi. For battery testing, select a protected 3.7 V nominal, 4.2 V charge-voltage LiPo whose specifications support the board's charging current and Wi-Fi current peaks. Check the exact board revision and cell datasheets before connecting power.

For a wearable enclosure, provide cable strain relief, rounded edges, clearance around the cell, and a necklace clasp that releases under tension. Charge off-body and validate the assembly before continuous wear.

[Board specifications and battery connections](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/) · [ESP32-S3 power supply guidance](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html)

## Getting started

### 1. Configure the web application

Use `web/` as the Vercel project root and connect a Neon PostgreSQL database. Run `web/schema.sql` against that database, then configure the following server-side environment variables.

| Variable | Value |
| --- | --- |
| `DATABASE_URL` | PostgreSQL connection string. |
| `DEVICE_TOKEN` | A randomly generated secret used by the pendant to upload events. |
| `READ_TOKEN` | A separate randomly generated secret used to retrieve statistics. |

Generate a different token for each role by running this command twice.

```sh
node -e "console.log(require('node:crypto').randomBytes(32).toString('hex'))"
```

Install the web dependency and deploy from `web/` after configuring the environment variables.

```sh
cd web
npm ci
vercel --prod
```

The production API must be reachable by the device. Its bearer-token checks control access to ingestion and statistics. The dashboard prompts for the read token and keeps it in the current page's input.

### 2. Configure and flash the firmware

1. Install **esp32 by Espressif Systems 3.3.13** in Arduino IDE.
2. Open `firmware/vattenhange/vattenhange.ino` and select **XIAO_ESP32S3**.
3. Copy `Config.example.h` to `Config.h` in the same sketch directory.
4. Enter a 2.4 GHz Wi-Fi SSID, Wi-Fi password, device token, and production endpoint ending in `/api/water`.
5. Add the PEM root certificate for the deployed domain's TLS certificate chain.
6. Connect the board by USB and upload. Enable **USB CDC On Boot** to read serial output over USB.

Make the first boot on the configured network so the device can set its clock. Entries recorded after a power loss and before clock synchronization have an unknown date and appear in the dashboard's undated total. Wi-Fi credentials and tokens belong in the ignored `Config.h` file.

### 3. Exercise the complete flow

1. Press the add button and check for a short LED blink. Refresh the dashboard with the read token and verify a one-liter increase.
2. Hold the undo button for approximately one second. Two short blinks confirm the correction. Refresh the dashboard and verify the original entry is excluded.
3. Disable Wi-Fi, record entries, then restore the network. The default retry interval is 30 minutes. Reduce `retrySeconds` temporarily for bench testing.
4. Repeat with a power interruption between recording and synchronization to verify the persistent queue on the physical board.
5. Measure sleep current and synchronization current on battery power with USB disconnected before estimating runtime.

## API

| Method | Endpoint | Authorization | Behavior |
| --- | --- | --- | --- |
| `POST` | `/api/water` | `DEVICE_TOKEN` | Accepts a batch of 1–32 events. Duplicate event IDs are ignored. |
| `GET` | `/api/water` | `READ_TOKEN` | Returns seven daily totals and an undated total. |

Each event carries an `id`, a nullable `target_id` for undo, and a nullable `recorded_at` Unix timestamp in seconds. A new water entry has `target_id` set to `null`. Undo events reference the original entry's UUID. A successful upload returns `{"received": <batch size>}`.

The current application models one pendant and one user's history. An undo action can remove the latest add entry once, including after upload. Earlier entries remain in the history.

## Repository layout

```text
firmware/vattenhange/
  vattenhange.ino     Arduino sketch entry point
  Pendant.cpp        Input, persistence, synchronization, and sleep
  Config.example.h   Placeholder device configuration
web/
  api/water.js       Authenticated ingestion and statistics
  public/            Dashboard HTML, CSS, and JavaScript
  schema.sql         PostgreSQL event table and index
  vercel.json        Deployment configuration
```

The dashboard interface and serial messages currently use Swedish. This repository's public history starts from a source-only export. Deployment credentials, Wi-Fi configuration, and local build dependencies are excluded through `.gitignore`.
