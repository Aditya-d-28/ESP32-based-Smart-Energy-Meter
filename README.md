# ESP32 based Smart Energy Meter

A low-cost energy meter for a single-phase home supply. It measures the
electricity used, works out the BESCOM bill, shows a UPI QR code to pay it, and
lets you see everything on your phone.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/block-diagram-dark.png">
  <img alt="Block diagram: the PZEM-004T measures the supply and sends readings to the ESP32, which drives the display, hotspot dashboard and Blynk" src="docs/block-diagram-light.png" width="640">
</picture>

## What it does

- Shows live voltage, current, power, power factor and frequency
- Counts the energy used in kWh and remembers it after a power cut
- Calculates the bill from the BESCOM LT-1 domestic tariff (FY2026-27)
- Shows a UPI QR code for the last bill
- Has its own Wi-Fi hotspot with a dashboard, so no internet is needed
- Can also send readings to the Blynk app, to view from anywhere

## What you need

- ESP32 DevKit V1 (30-pin)
- PZEM-004T V4.0 (100 A) with its current transformer (CT)
- 2.4" ILI9341 TFT display (SPI)
- KY-040 rotary encoder
- Push button, used as BACK
- DS3231 mini RTC module
- 5 V USB adapter and cable
- Breadboard and jumper wires

> **Warning: mains voltage can kill.** Switch off and unplug the supply before
> touching the mains side, keep it covered, and get someone experienced to check
> the wiring. Steps 1 to 4 below need only USB power.

## Setup

### 1. Wire the low-voltage side

Pin positions differ between 30-pin boards, so follow the labels printed on
yours.

| Module | Module pin | ESP32 pin |
|---|---|---|
| TFT display | VCC | 3V3 |
| | GND | GND |
| | SDI (MOSI) | GPIO 23 |
| | SCK | GPIO 18 |
| | CS | GPIO 5 |
| | DC | GPIO 2 |
| | RESET | GPIO 4 |
| | LED | GPIO 15 |
| Rotary encoder | CLK | GPIO 32 |
| | DT | GPIO 33 |
| | SW | GPIO 25 |
| | GND | GND |
| BACK button | one leg | GPIO 26 |
| | other leg | GND |
| DS3231 RTC | + | 3V3 (not 5 V) |
| | D (SDA) | GPIO 21 |
| | C (SCL) | GPIO 22 |
| | 5th pin, unlabelled | GND (not the NC pin) |
| PZEM-004T | 5V | VIN |
| | GND | GND |
| | TX | GPIO 16, after the check in step 5 |
| | RX | GPIO 17 |

The full circuit is in the
[circuit diagram](Report%20Figures/Fig%204.8%20Circuit%20diagram.png).

### 2. Get the code

Install [VS Code](https://code.visualstudio.com/) with the
[PlatformIO](https://platformio.org/install/ide?install=vscode) extension, then:

```bash
git clone https://github.com/Aditya-d-28/ESP32-based-Smart-Energy-Meter.git
```

Open the folder in VS Code. PlatformIO downloads the libraries by itself. Run
the `pio` commands below in the PlatformIO terminal.

### 3. Add your details

Copy `src/secrets.example.h` to `src/secrets.h` and fill it in:

| Setting | What to enter |
|---|---|
| `WIFI_AP_PASSWORD` | A password for the meter's hotspot, 8 to 63 characters |
| `WIFI_STA_SSID`, `WIFI_STA_PASSWORD` | Your router or phone hotspot (optional, needed for Blynk) |
| `UPI_VPA`, `UPI_PAYEE_NAME` | The UPI ID and name that the bill should pay |
| `BLYNK_...` | Your Blynk device details (optional, see below) |

Git ignores `secrets.h`, so your passwords are not uploaded.

Then set `SANCTIONED_LOAD_KW` in `src/config.h` to the sanctioned load printed on
your electricity bill.

### 4. Try it without mains

This version uses simulated readings, so you can test the display, knob and menu
on USB power alone:

```bash
pio run -e bench -t upload
```

It adds simulated energy to the stored total. Before real use, clear it with
`pio run -t erase`. This also clears saved bills and settings.

### 5. Connect the PZEM-004T

**5 V check:** some PZEM modules send 5 V signals, which can damage the ESP32.
With the PZEM powered and its TX pin not connected to the ESP32, measure TX to
GND with a multimeter:

- **About 3.3 V:** connect TX to GPIO 16 directly.
- **About 5 V:** connect it through a voltage divider, with 1 kΩ in series and
  2 kΩ to GND.

With the supply switched off, connect live and neutral to the PZEM's voltage
terminals and the CT to its CT terminals. Pass **only one** load wire, live or
neutral, through the CT.

### 6. Upload the real firmware

Unplug the meter from the mains before connecting it to your computer, then run:

```bash
pio run -e esp32doit-devkit-v1 -t upload
```

## Using the meter

| Control | Action |
|---|---|
| Turn the knob | Move through the pages or menu |
| Press the knob | Open the menu or the selected item |
| Hold the knob for 1 second | Confirm closing a bill or resetting the session |
| Press BACK | Go back one level |

The home screen changes by itself between live readings, energy and status.
Any other page returns to the home screen after 30 seconds without input.

![The meter's screens](docs/screens.png)

| Screen | What it shows |
|---|---|
| Live | Power being used now, in the ring. The ring fills up as power approaches your sanctioned load and turns amber above it. Voltage, current, power factor and frequency are on the right |
| Energy | Total units (kWh) used, units since the last session reset, the bill so far, and the PZEM's own count for comparison |
| Status | Time since power-on, whether the PZEM is answering, when the total was last saved, router connection and free memory |
| Current Bill | Every charge in the running bill, and the total |
| Statistics | Highest and average power, and lowest and highest voltage, this session |

At the top right are the time and the router connection: green when connected,
grey while connecting, amber when not found (it tries again every 5 minutes). Rings instead of the Wi-Fi symbol
mean no router is set up. `---` means there is no reading.

**Make a bill:** open Billing → Current Bill and hold the knob for 1 second. This
closes the bill and starts a new one.

**Pay a bill:** open Billing → Pay Last Bill and scan the QR code with any UPI
app. The meter cannot tell whether the payment went through, so check it in the
app.

**View on your phone:** join the `SmartMeter` Wi-Fi with the password you set, and
open `http://192.168.4.1`. The page is view-only.

## Blynk (optional)

1. Create a template and a device on [blynk.cloud](https://blynk.cloud).
2. Add these datastreams:

   | Pin | Value | Unit |
   |---|---|---|
   | V0 | Voltage | V |
   | V1 | Current | A |
   | V2 | Power | W |
   | V3 | Energy | kWh |
   | V4 | Running bill | Rs |
   | V5 | Power factor | |
   | V6 | Frequency | Hz |

3. Uncomment the three Blynk lines in `secrets.h`, fill in the device details,
   and upload again.

Power, energy and bill are sent every 5 minutes, to stay within the free plan's
monthly limit. Set `BLYNK_LIVE` to 1 to send all seven every 5 seconds, but only
for a short demo, as it uses up the month's limit in about 6 hours.

## Settings you may want to change

These are in `src/config.h`, except the tariff.

| Setting | Meaning |
|---|---|
| `POWER_CUTOFF_W` | Power at or below this is counted as zero (default 5 W) |
| `ENC_REVERSED` | Set to `true` if the knob works backwards |
| `ENC_STEPS_PER_DETENT` | Raise it if one click moves two rows, lower it if two clicks move one |
| `STA_RETRY_MS` | How often to look for the router again when it is missing (default 5 minutes). Each try can briefly disconnect phones from the meter's hotspot |
| `NVS_SAVE_MS` | How often the total is saved (default 60 s). Saving much more often wears out the flash memory |
| Tariff rates | In `src/Billing.h`. Update them when BESCOM changes its rates |

### Noise floor procedure

The meter may show a small power even with nothing connected. To set the cutoff:

1. Switch off every load, open the serial monitor with
   `pio device monitor -b 115200`, and let it run for 10 minutes.
2. Note the highest value in the `power` column.
3. Set `POWER_CUTOFF_W` to about 1.5 times that value and upload again.

## Troubleshooting

| Problem | Try this |
|---|---|
| "No sensor data" on the display | Check that the PZEM has mains supply, and that TX and RX are not swapped |
| White or blank display | Check the DC and RESET wires |
| Picture rotated or colours wrong | Your display panel is different: change `TFT_MADCTL_LANDSCAPE` in `config.h` |
| Bill says "date unknown" | Check the RTC wiring, or connect the meter to the internet once |
| "UPI not set up" | Fill in `UPI_VPA` in `secrets.h` and upload again |
| Phone cannot open the dashboard | Join the meter's own Wi-Fi, and turn off mobile data if the page does not load |
| Blynk shows the device offline | Check the router name and password. The meter tries again every 5 minutes, so after a power cut give it a few minutes |

## Good to know

- This is a student prototype, not a certified meter. Do not use it for official
  billing.
- It works on single-phase supply only, and is less accurate with very small
  loads.
- The bill does not include the monthly fuel adjustment charge, subsidies or
  arrears, so it can differ from your actual bill.
