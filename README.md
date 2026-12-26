# ESP32 based Smart Energy Meter

A low-cost single-phase energy meter for homes, built around an ESP32 and a
PZEM-004T module. It measures and stores the energy used, works out the BESCOM
electricity bill, shows a UPI QR code to pay it, and can be read on a phone.
Final-year engineering project.

![Block diagram](Report%20Figures/Fig%203.1%20Block%20diagram.png)

## Features

- Live voltage, current, power, power factor and frequency on a 2.4" TFT
- Its own kWh total, saved in flash every 60 s and restored after a power cut
- Menu operated with a rotary encoder and a BACK button
- Bill calculated from the BESCOM LT-1 domestic tariff, FY2026-27 (§12)
- UPI QR code for the last bill, on the display and on the phone (§14)
- Web dashboard on the meter's own Wi-Fi hotspot, no internet needed (§13)
- Optional Blynk cloud dashboard for viewing from anywhere (§13)
- DS3231 clock, so bill dates stay right without internet
- Readings logged over serial as CSV (§8)
- Bench mode: the full interface on USB power, with simulated readings (§2)

## Hardware

| Part | Notes |
|---|---|
| ESP32 DevKit V1 (30-pin) | |
| PZEM-004T V4.0, 100 A | with its ring-type current transformer |
| 2.4" ILI9341 TFT | SPI, 320×240 |
| KY-040 rotary encoder | plus a push button for BACK |
| DS3231 mini RTC | |
| 5 V USB adapter | powers the ESP32 |

The full circuit is in [the circuit diagram](Report%20Figures/Fig%204.8%20Circuit%20diagram.png),
and the pins are listed in §1.

## Quick start

1. Install [PlatformIO](https://platformio.org/).
2. Copy `src/secrets.example.h` to `src/secrets.h` and fill it in. Git ignores
   this file. Change the hotspot password from the example.
3. Try the interface without mains: `pio run -e bench -t upload`
4. Flash the real firmware: `pio run -e esp32doit-devkit-v1 -t upload`
5. Join the meter's hotspot from a phone and open `http://192.168.4.1`.

> **Mains voltage can kill.** Read §15 before wiring anything to the supply.

## Test results

Compared with a laboratory bench meter, three readings for each load:

| Load | Error in power |
|---|---|
| Bulb, about 45 W | −0.67% to +0.22% |
| Heater, about 750 W | −0.24% to −0.13% |

In a one-hour test the meter recorded 0.745 kWh, the PZEM's own counter
0.746 kWh and the bench meter 0.75 kWh. Only these two loads were tested, both
with a power factor close to 1. A timed power-cut test has not been recorded.

## Limitations and future scope

This is a prototype, not a certified revenue meter. It is single-phase only, is
less accurate at very light loads, and cannot confirm whether a UPI payment went
through. In future it could be paired with relays or smart circuit breakers, so
that loads can be switched off remotely.

---

## 1. Wiring

> ### Verify every pin against your board's silkscreen before wiring.
> 30-pin ESP32 DevKit boards are **not** standardised between manufacturers.
> Two boards with the same 30-pin outline can have different pin orders, and
> some omit pins entirely. Check the silkscreen, not this table, if the two
> disagree — then fix `src/config.h` and the matching `build_flags` in
> `platformio.ini`. The build will stop you if you change only one of them.

### ILI9341 TFT (2.4", 320×240, SPI)

| TFT pin | ESP32 GPIO | Notes |
|---|---|---|
| VCC | 3V3 | |
| GND | GND | |
| SDI / MOSI | **23** | VSPI default |
| SCK | **18** | VSPI default |
| CS | **5** | |
| DC / RS | **2** | |
| RESET | **4** | |
| LED / BL | **15** | PWM dimming, driven by `DisplayManager` |
| SDO / MISO | *not connected* | Write-only bus — see §7 |

### PZEM-004T V4.0 (UART2)

| PZEM pin | ESP32 | Notes |
|---|---|---|
| TX | GPIO **16** (RX2) | **Check the voltage first — see §6** |
| RX | GPIO **17** (TX2) | |
| 5 V | 5V / VIN | The TTL side needs 5 V, not 3.3 V |
| GND | GND | |

**One** conductor of the load (live *or* neutral, not both) passes through the CT
ring. The mains side of the PZEM is out of scope for this firmware —
this assumes your rig is already built and safe.

### EC11 rotary encoder + BACK button

All four inputs use the ESP32's internal pull-ups and are **active LOW**. No
external resistors, no external pull-ups.

| Signal | ESP32 GPIO | Other end |
|---|---|---|
| Encoder A (CLK) | **32** | encoder CLK |
| Encoder B (DT) | **33** | encoder DT |
| Encoder common | GND | encoder GND / C |
| Encoder push (SELECT) | **25** | switch leg 1 |
| BACK button | **26** | switch leg 1 |
| Both switches' other leg | GND | |

### DS3231 mini RTC

| Mini pin | ESP32 |
|---|---|
| + | 3V3 (not 5 V) |
| D (SDA) | **21** |
| C (SCL) | **22** |
| NC | — |
| 5th pin, unlabelled (−) | GND — not NC; on NC the RTC answers only sometimes |

The RTC sets the clock at boot; every NTP sync writes the correct time back.

### Why these pins and not others

| Avoided | Reason |
|---|---|
| GPIO 0 | Not broken out on many 30-pin boards; also a boot strapping pin |
| GPIO 6–11 | Hard-wired to the SPI flash chip — using them bricks the boot |
| GPIO 12 | MTDI strapping pin; held high at boot the chip may refuse to start |
| GPIO 34, 35, 36, 39 | Input-only **and no internal pull-ups** — unusable for our buttons without adding external resistors |

---

## 2. Build and upload

### Secrets — do this once

```bash
cp src/secrets.example.h src/secrets.h
```

Then edit `src/secrets.h`: the hotspot password, optionally a router or phone
hotspot to join, and your UPI ID. `secrets.h` is gitignored. Without it the build
still succeeds using the example (password `smartmeter`, no UPI payee), and the
serial log says so at boot.

```bash
pio run                                       # build both environments
pio run -e esp32doit-devkit-v1 -t upload      # flash the real firmware
pio device monitor -b 115200                  # watch the CSV stream
```

### Bench mode — no mains, no PZEM

```bash
pio run -e bench -t upload
```

Identical firmware with `MeterReader` fed by `FakeSource` instead of a PZEM:
a slow 120 s sine from ~20 W to ~1100 W, jittering mains voltage, a synthetic
"PZEM" counter. The entire UI, menu, accumulator and NVS path run on USB power
with nothing else connected. Build this **first** and verify the encoder and
menu before you go anywhere near mains.

To exercise the comms-error banner without unplugging anything, set
`-DFAKE_FAIL_EVERY=12` in the `[env:bench]` block.

### Wiping the stored total

```bash
pio run -t erase          # erases all flash including NVS, then re-upload
```

Use this to test the first-ever-boot path (it must come up at exactly 0.0000 kWh).

### Host-side logic check

The energy integration and the menu state machine are plain C++ with no Arduino
dependencies, so they can be checked without hardware:

```bash
g++ -std=c++11 -I src test/test_logic.cpp src/MenuSystem.cpp -o test_logic
./test_logic          # -> "all checks passed"
```

This covers the `millis()` rollover, the low-current cutoff, NaN handling, the
one-hour-100 W acceptance figure, that BACK from any depth reaches HOME, and the
quadrature decoder — including that 20 detents give exactly 20 movements in both
directions and that contact bounce contributes nothing. Phase 2 adds a
hand-computed bill checked to the paisa, telescopic slab maths, the UPI link's
escaping and overflow handling, and a walk of every row in the menu table. It is
a direct g++ build, **not** `pio test`.

---

## 3. Libraries — verified, not assumed

Checked against the PlatformIO registry rather than taken on trust:

| Library | Registry name | Version | Verdict |
|---|---|---|---|
| PZEM | `mandulaj/PZEM-004T-v30` | 1.1.2 | Used. Note the registry name is `PZEM-004T-v30`, **not** `PZEM004Tv30` — the header is `PZEM004Tv30.h`. |
| TFT | `bodmer/TFT_eSPI` | 2.5.43 | Used. |
| Encoder | `madhephaestus/ESP32Encoder` | 5.0.0 | **Not used** — see below. |
| Wi-Fi, web server, QR | Arduino core `espressif32` 2.0.17 | built in | Used. `WiFi`, `WebServer`, and ESP-IDF's `qrcode` component. Nothing added to `lib_deps`. |

A separate QR library (such as `ricmoo/QRCode`) is deliberately **not** used. Its
header is also called `qrcode.h`, which collides with the one already in the
core. The core's encoder does the job without the name clash.

### PZEM API, as actually found in the source

```cpp
PZEM004Tv30 dev(Serial2, PIN_PZEM_RX, PIN_PZEM_TX);   // ESP32 overload
float v = dev.voltage();   // NAN on a failed read
float i = dev.current();
float p = dev.power();
float e = dev.energy();    // the module's own kWh counter
float f = dev.frequency();
float pf = dev.pf();
```

Two behaviours worth knowing, both confirmed in the library source:

- Every getter returns `NAN` when the underlying Modbus transaction fails. The
  firmware checks with `isnan()` and never treats a failure as zero.
- The library caches one register read for 200 ms, so calling all six getters
  back to back costs a single transaction, not six.

The library object is constructed lazily on first use rather than at global
scope, because its constructor calls `Serial2.begin()` and running that before
the Arduino core has finished starting up is asking for trouble.

### Why the encoder is hand-rolled

`ESP32Encoder` is maintained, but its current major version is built on the
ESP-IDF 5 PCNT driver, which pins the project to a particular Arduino-core
generation. A final-year project that still has to build in six months does not
need that coupling for what amounts to twenty lines of decoding.

`InputManager` uses a 16-entry quadrature lookup table driven by interrupts on
both A and B. Illegal transitions (both bits changing at once, which is what
contact bounce looks like) map to `0`, so bounce contributes nothing rather than
registering a phantom step. Sub-steps accumulate and one `UiEvent` is emitted per
`ENC_STEPS_PER_DETENT` transitions — so one physical click gives exactly one menu
move, not four.

The decode itself (`quadStep`, `takeDetent`) lives in `InputManager.h` and touches
no Arduino types, so the host test drives it directly; `InputManager.cpp` is only
the pins and the ISR around it.

`ENC_STEPS_PER_DETENT` must equal the number of transitions your encoder emits
per click. It is a divisor, so **lower is more sensitive**:

| Symptom | Meaning | Fix |
|---|---|---|
| One click moves nothing; two clicks move one row | Divisor too high | Lower it |
| One click jumps two or more rows | Divisor too low | Raise it |

Bare EC11s are usually 4. The KY-040 breakout on this build is **2**, which is the
current default. If clockwise scrolls the wrong way, set `ENC_REVERSED = true` —
cheaper than re-soldering.

### TFT_eSPI configuration

Configured entirely through `build_flags` in `platformio.ini`. **Do not edit
`User_Setup.h`** — `-DUSER_SETUP_LOADED=1` makes the library skip it, so a fresh
clone of this repo builds correctly with no manual steps inside `.pio/libdeps`.

---

## 4. Architecture

```
src/
  main.cpp            scheduling and wiring only; no measurement logic
  config.h            every pin, interval and threshold
  secrets.example.h   template for secrets.h (Wi-Fi passwords, UPI ID)
  MeterReader.{h,cpp} IMeterSource interface + PzemSource + FakeSource,
                      plus polling, comms health and session statistics
  EnergyStore.{h,cpp} kWh integration + NVS persistence, incl. billing cycle
  Billing.h           tariff table, bill maths, UPI link  (pure, host-tested)
  InputManager.{h,cpp} the ONLY file that touches encoder/button pins
  MenuSystem.{h,cpp}  navigation as a data-driven tree
  UiState.h           one frame of state, shared by the TFT and the web page
  DisplayManager.{h,cpp} all TFT rendering, including the payment QR
  NetManager.{h,cpp}  hotspot, router link, NTP clock, web server
  dashboard_html.h    the dashboard page, self-contained
```

Two boundaries are load-bearing:

- **`IMeterSource`.** Nothing above it knows whether a PZEM exists. That is what
  makes bench mode a build flag rather than a fork.
- **`InputManager`.** Nothing outside it reads GPIO 32/33/25/26. Changing the
  input hardware means replacing that one file.

`MenuSystem` is a table:

```cpp
static const MenuNode MENU_NODES[] = {
    {"Home",          ScreenId::HOME,   -1,  1, 1, MenuAction::NONE},
    {"Menu",          ScreenId::MENU,    0,  2, 5, MenuAction::NONE},
    ...
    {"Current Bill",  ScreenId::BILL,    4, -1, 0, MenuAction::CLOSE_CYCLE},
    ...
};
```

Phase 2 proved this out. Billing, Pay Last Bill and Network were added as rows
plus a `ScreenId` each, with no change to the navigation logic. The last column
says what a long press does on that screen, so "hold SELECT to confirm" is also
table data now. A list shows at most five rows, so a sixth item goes into a
sub-list; the host test walks every row and fails on a mis-numbered one.

### Screens

```
HOME (auto-cycles every 4 s; scroll to page manually)
  ├─ Live readings   V, I, P, PF, Freq
  ├─ Energy          our kWh (large), PZEM kWh + session (smaller)
  └─ Status          uptime, comms OK/FAIL, last NVS save, free heap

SELECT from HOME -> MENU
  ├─ Live Readings   -> returns to HOME
  ├─ Energy          -> both counters side by side, session, difference
  ├─ Billing
  │    ├─ Current Bill    running bill for the open cycle
  │    │                  (hold SELECT 1 s to close it — see §12)
  │    └─ Pay Last Bill   UPI QR for the last closed bill (§14)
  ├─ Statistics      -> peak W, average W, min/max V, runtime
  └─ Settings
       ├─ Reset Session   (hold SELECT 1 s to confirm)
       ├─ Backlight       (encoder adjusts live, saved to NVS)
       ├─ Network         hotspot, dashboard URL, router, clock
       └─ About
```

BACK goes up one level from anywhere. From HOME it does nothing.

### Rendering

The screen is cleared **only when the layout changes**. On every other refresh
each numeric field is formatted to a string, compared against the string already
on screen, and repainted through a `TFT_eSprite` only if it differs. Moving the
menu cursor repaints two rows, not the screen.

Comparing formatted strings rather than floats also means there is no
floating-point equality comparison anywhere in the render path — what the user
sees *is* the string, so that is the right thing to compare.

### Colour

Normal state is white on near-black, with cyan on the single number this project
exists to produce. **Red and amber are deliberately unspent**: a palette that
already shouts has nothing left to shout with when something is wrong. The comms-failure banner is therefore inverted
black-on-white, which is just as impossible to miss.

---

## 5. The energy accumulator

```cpp
energy_Wh += power_W * (elapsed_ms / 3600000.0);
```

- `elapsed_ms` comes from real `millis()` deltas, never an assumed 1000 ms.
- Rollover is handled by unsigned subtraction, so the ~49.7-day `millis()` wrap
  cannot inject a gigantic interval. A meter left running *will* hit this.
- The accumulator is `double`. A `float`'s 24-bit mantissa cannot represent the
  ~0.03 Wh added each second once the total reaches a few thousand Wh — a float
  accumulator silently stops advancing, within days of continuous running.
- This is kept entirely separate from the PZEM's own counter. Both are displayed
  and both are logged; the gap between them over a long run is a real result for
  the report.

### Failed reads

A failed read arrives as `NaN`. The cutoff comparison is written as
`!(power > cutoff)` rather than `power <= cutoff` specifically so `NaN` falls
into the zero branch instead of propagating into the stored total. The
integration clock is still re-baselined, so a comms outage is **under-counted,
never guessed at** — the alternative would be crediting the whole outage at
whatever power happened to be read when the link came back.

### NVS persistence and write endurance

Saved every **60 s**, and only if the total moved by at least **0.05 Wh** (about
3 seconds of a 60 W bulb). An idle meter writes nothing at all.

Why 60 s and not every loop:

- Flash endurance is ~100,000 erase cycles per sector.
- The default `nvs` partition is 20 KB = five 4 KB pages. NVS is append-only
  within a page and packs roughly 126 primitive entries into one before erasing.
- 60 s interval → 1,440 writes/day → ~11 page erases/day spread across the
  partition → roughly **3 erase cycles per page per day**, or on the order of
  **90+ years** before wearing out a sector.
- Saving on every loop iteration instead (~20 Hz) would be ~1.7 million writes a
  day and would destroy the partition in **weeks**.

Restore happens in `setup()` *before* the first render, so a power cut never
shows a momentary `0.000 kWh` on the way back up. First-ever boot with no stored
key initialises to 0 cleanly, and a stored value that is negative or `NaN` is
treated as a fresh meter rather than displayed as nonsense.

---

## 6. PZEM TTL voltage — check this on YOUR module

**Do not assume this is fine.** PZEM-004T boards ship with differing TTL
levels, and a 5 V output into an ESP32 GPIO is out of spec.

**Before connecting PZEM TX to GPIO 16:**

1. Power the PZEM (5 V on its TTL header + mains on the measurement side).
2. Leave its TX pin **disconnected** from the ESP32.
3. Measure PZEM **TX to GND** with a multimeter. Idle UART sits at logic high, so
   this reads the module's logic level directly.

| Reading | Action |
|---|---|
| ~3.3 V | Connect directly. |
| ~5 V | **Do not connect directly.** Add a divider on PZEM TX → GPIO 16: 1 kΩ in series, 2 kΩ to GND (5 V → 3.3 V), or use a proper bidirectional level shifter. |

The other direction (ESP32 TX → PZEM RX) is usually tolerated, since 3.3 V often
clears a 5 V input's threshold — but "usually" is doing real work in that
sentence. If reads are intermittent after the divider is fitted, a level shifter
on both lines is the fix.

---

## 7. A note on TFT MISO

MISO is intentionally left unconnected (`-DTFT_MISO=-1`): the firmware only
ever writes to the panel. The consequence: **the panel cannot be read
back**, so `DisplayManager::begin()` cannot detect a dead ribbon cable. What it
*can* catch is the common build mistake — driver macros that disagree with the
physical panel — by checking the reported dimensions after `setRotation(1)`.

Either way, a failed display does not take the meter down: every render call
no-ops, and measurement, accumulation, NVS saving and CSV logging carry on
untouched. You will see `# TFT init check failed - continuing headless` on the
serial port.

---

## 8. Serial CSV output

115200 baud. Header once at boot, then one line every 5 s:

```
millis,voltage,current,power,pf,freq,energy_ours_kWh,energy_pzem_kWh
12345,230.4,0.435,99.8,0.99,50.01,0.1234,0.123
```

Lines beginning with `#` are comments (banner, restored total) and can be
deleted or ignored on import.

**Unknown values are left as empty fields, not zeros.** A spreadsheet averaging a
column with injected zeroes will quietly lie to you about your results.

The format is unchanged in Phase 2, so logs from both phases paste into the same
sheet. Billing and network status are on the dashboard (§13), not in the CSV.

---

## 9. Noise floor procedure — do this before trusting any long run

A 100 A CT reports tens of milliamps with nothing connected. Left
alone, that integrates into phantom kWh overnight and ruins a 30-minute
no-load test. `POWER_CUTOFF_W` in `config.h` defaults to a deliberately
conservative **5.0 W**. Measure your own and tune it:

1. Flash the real firmware. Energise the rig with the CT in place and
   **no load switched on**.
2. Capture the serial CSV for **at least 10 minutes**.
3. In your spreadsheet, take the **maximum** of the `power` column — not the
   average. That is your noise floor.
4. Set `POWER_CUTOFF_W` to roughly **1.5× that maximum**, rounded up.
5. Re-flash and repeat the 30-minute no-load test. The `energy_ours_kWh` column
   must not increase at all.

Trade-off worth stating in your report: the cutoff is why the meter cannot see
a 3 W phone charger. That is the deliberate price of not inventing energy
overnight, and it is the same trade-off real meters make (they specify a
"starting current" below which they do not register).

---

## 10. Calibration and validation

### First, a warning about the CT range

A 100 A CT measuring a 100 W bulb at 230 V is measuring **0.43 A — about
0.4% of its range**. Current transformers are least accurate at the bottom of
their range, and this is the very bottom. Expect meaningfully worse than the
module's headline accuracy there.

If the one-hour bulb test misses the ±5% window, **that is most likely the CT,
not the firmware.** Separate the two before blaming your code:

1. Validate first with the **largest resistive load you safely can** (a 1–2 kW
   heater or kettle, several bulbs in parallel). At 5–10 A the CT is in a range
   where it behaves.
2. If the error is small at high current and large at low current, it is the CT
   characteristic — measure it, tabulate it, and report it. That is a legitimate
   and genuinely interesting result, not a failure.
3. Only if the error is large at *both* ends should you suspect the firmware.

### Incandescent bulbs are not constant-power

A tungsten filament's resistance rises with temperature, so a bulb's actual draw
tracks roughly **P ∝ V^1.6**:

| Mains voltage | 100 W nominal bulb actually draws |
|---|---|
| 215 V | ~90 W |
| 230 V | 100 W (rated) |
| 240 V | ~107 W |

So compute your expected kWh from the **measured** voltage, not from the number
printed on the bulb. A 7% "error" at 240 V may be the bulb behaving exactly as
physics says it should.

### Procedure

1. Note the load and the observed steady-state voltage.
2. Record the starting `energy_ours_kWh` and `energy_pzem_kWh`.
3. Run for a measured duration (an hour is the acceptance case; longer is better
   for the report).
4. Record the ending values and compute:
   - expected kWh = (measured W × hours) / 1000
   - error % = (measured − expected) / expected × 100
5. Repeat at least three times, and at more than one power level.

### Logging table

| Run | Load | Duration (h) | Mains V (avg) | Measured W (avg) | Expected kWh | Our kWh | PZEM kWh | Our error % | PZEM error % | Our vs PZEM % |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 100 W bulb | 1.00 | | | | | | | | |
| 2 | 100 W bulb | 1.00 | | | | | | | | |
| 3 | 2× 100 W bulb | 1.00 | | | | | | | | |
| 4 | ~1.5 kW heater | 0.50 | | | | | | | | |
| 5 | No load | 0.50 | ~230 | ~0 | 0.000 | | | — | — | — |

The last two columns are the interesting ones for the report: column 9 is
absolute accuracy against a known load; column 11 is how closely our integrated
accumulator tracks the module's own counter, which is a check on the integration
maths independent of CT accuracy.

---

## 11. Acceptance criteria — how to check each one

| Criterion | How to verify |
|---|---|
| Builds clean, no warnings | `pio run` — both environments, zero warnings |
| No-load accumulator does not creep over 30 min | §9, after tuning `POWER_CUTOFF_W` |
| 100 W bulb / 1 h → 0.095–0.105 kWh | §10, and read the CT-range warning first |
| Reading survives a power cut | Note the total, pull power, re-apply. Loss under one 60 s save interval is expected |
| Unplugging the PZEM UART shows an error within ~10 s | 5 failed polls at 1 s each ≈ 5 s. Values go to `---` and the inverted banner appears. Reconnect: the stored total is unchanged |
| 20 detents → exactly 20 menu movements, both directions | Bench build, MENU screen. The decoder is proven by the host test, so a miscount here is the encoder or the config, not the maths — retune `ENC_STEPS_PER_DETENT` per the table in §3 |
| BACK from any depth reaches HOME in that many presses | Covered by the host test; confirm by hand from Settings → About |
| No visible flicker on live pages | Bench build, watch HOME page 0 for a minute |

### Phase 2

| Criterion | How to verify |
|---|---|
| Bill matches the tariff to the paisa | Host test: 100 kWh on 1 kW → Rs 894.89 (§12 shows the working) |
| Closing a bill survives a power cut | Close a bill, pull power, re-apply. Pay Last Bill shows the same amount and date; Current Bill restarts near zero |
| A short press never closes a bill | Host test, and by hand: tap SELECT on Current Bill, nothing changes |
| Dashboard works with no router | Leave `WIFI_STA_SSID` empty, join the hotspot from a phone, open the URL on Settings → Network |
| Dashboard shows unknown as unknown | Bench build with `FAKE_FAIL_EVERY`, or unplug the PZEM: the page shows the banner and `---`, never 0 |
| Router missing doesn't break the hotspot | Set `WIFI_STA_SSID` to a network that isn't there. After ~30 s Network shows "gave up" and the phone stays connected |
| Bill dates are in IST | Join a router with internet, close a bill, check the date on Pay Last Bill against your phone |
| QR pays the right amount | Scan it with a UPI app. It must open pre-filled with the payee and the amount on screen. **Back out without paying** |

---

## 12. Billing

The bill follows **BESCOM LT-1 Domestic, FY2026-27** (1 Apr 2026 – 31 Mar 2027).
The 2025 tariff order moved domestic from LT-2(a) to LT-1 and merged the old
slabs into one band, so today there is one energy rate:

| Line | Rate | Source |
|---|---|---|
| Energy charge | Rs 5.80 / kWh | KERC Tariff Order 2025 (All ESCOMs), Annexure 9, Tariff Schedule LT-1, p.534 |
| Fixed charge | Rs 150 / kW of sanctioned load / month | same |
| Pension & gratuity surcharge | Rs 0.35 / kWh | KERC order, 18 March 2025 (0.36 → 0.35 → 0.34 over FY26–FY28) |
| FY25 true-up charge | Rs 0.56 / kWh | KERC APR order, 17 April 2026 (May 2026 – April 2027) |
| Electricity tax | 9% | GoK Notification No. 24, 19 July 2018 |

Worked example, used by the host test (100 kWh, 1 kW sanctioned):

```
energy     100 × 5.80                      = 580.00
fixed      1 × 150                         = 150.00
surcharge  100 × (0.35 + 0.56)             =  91.00
tax        9% of (580.00 + 150.00 + 91.00) =  73.89
total                                      = 894.89
```

Each line is rounded to the paisa before the total is taken, so the printed
lines always add up to the printed total. The slab walk is telescopic (each band
at its own rate) and is tested against a made-up three-band tariff, so a future
tariff with slabs is a new table in `Billing.h`, not new code.

**Set `SANCTIONED_LOAD_KW` in `config.h`** to the figure on your own BESCOM bill.

### Assumptions — state these in the report

- **The 9% tax is applied to energy + fixed + surcharges**, reading the
  notification's "charges payable" as covering all three. If your bill taxes
  only energy + fixed, the difference on the example is Rs 8.19.
- **Not modelled:** the monthly fuel adjustment charge, which changes every
  month; the Gruha Jyothi subsidy, which depends on the household; and arrears
  and interest.
- **Units are fractional.** A real bill uses whole units, the difference between
  two meter readings. Fractional units show the accumulator working during a
  one-hour demo, where whole units would round to nothing.
- **Each closed cycle is one month's fixed charge,** whatever its length. It
  plays the role of the meter reader's monthly visit.

### The billing cycle

A cycle runs from one close to the next. On a meter that has never closed one,
the first cycle starts at zero, so it covers everything since installation.
**Billing → Current Bill** shows the running bill; **hold SELECT for 1 s** to
close it. What the cycle used becomes the last bill, and a new cycle starts at
the current total.

Closing is written to NVS straight away (`cyc_wh`, `bill_wh`, `bill_ts` in the
`energy` namespace), so a power cut a second later cannot reopen it. Closes are
rare, so they cost nothing against the write budget in §5. The bill's date comes
from NTP (§13). If the clock has never been set, the bill is stored with no date
and shows "date unknown" rather than a guessed one.

The last bill is stored as **units**, and its amount is recomputed from the
current tariff. Re-flashing with a new tariff therefore re-prices it.

---

## 13. Wi-Fi and the dashboard

The meter **always runs its own hotspot** (`WIFI_AP_SSID`, default
`SmartMeter`). Join it from a phone and open the address shown on
**Settings → Network** (normally `http://192.168.4.1`). This works anywhere,
exam hall included, with no router and no internet.

The page shows everything the TFT does: live readings, both kWh counters, the
running bill and the last bill. It refreshes every 2 s from `/api`, which returns
the same data as JSON. Like the CSV, unknown values are `null`, never `0`.

**The dashboard is read-only.** Nothing on the web page can reset the session or
close a bill; those stay on the device, behind a long press. Anyone on the
hotspot can see your readings, so set your own password in `secrets.h`.

### Joining a router as well (optional)

Set `WIFI_STA_SSID` / `WIFI_STA_PASSWORD` to a router or a phone hotspot that
has internet. The meter joins it alongside its own hotspot, and that link sets
the clock over NTP (IST). The clock is used only for bill dates.

If the router can't be reached within **30 s**, the meter stops trying until the
next reboot. While the radio is hunting for a missing router it changes channel,
and the hotspot has to move with it, which drops phones off the dashboard. A
working hotspot matters more than a router that isn't there.

### Why a slow phone can't freeze the meter

The core's `WebServer` is synchronous, so `loop()` waits while each response is
handed to the TCP stack. That is instant while the response fits in the socket's
5,760-byte send buffer, and can take up to 10 s once it doesn't. A phone walking
out of range halfway through a page would then freeze the buttons. The page is
about 4.7 KB and the JSON about 650 bytes, and a `static_assert` fails the build
if the page outgrows the buffer. Keep it small when you edit it.

What is **not** fixed: reading a request uses a 1 s timeout per line. A client
that sends half a request and then goes quiet holds `loop()` for a few seconds.
A client deliberately dripping bytes could hold it longer, but it would need the
hotspot password first. During such a stall the encoder still counts (it is
interrupt-driven), and energy is integrated from real `millis()` deltas, so no
energy is lost; the screen and buttons just pause. The full fix is running the
web server in its own FreeRTOS task on the other core, with a mutex-guarded copy
of the state. That is not worth doing unless this is actually seen.

### Why Wi-Fi doesn't wear out the flash

The Arduino core normally saves Wi-Fi settings to NVS every time Wi-Fi starts.
That is the same partition that holds the energy total, whose writes §5 budgets
carefully. `WiFi.persistent(false)` turns it off; the settings come from
`secrets.h` on every boot anyway.

### Commissioning, and what it has not been checked against

Serial prints the hotspot name and URL at boot, and warns if the example secrets
are in use. On the bench rig the hotspot has served the dashboard to a phone,
the meter has joined a router, and NTP has set the clock (and the RTC). The
dashboard was **not** reachable through the router: the home router blocks
devices from reaching each other, so use the hotspot or Blynk for remote view.

### Blynk cloud dashboard

With `BLYNK_TEMPLATE_ID`, `BLYNK_TEMPLATE_NAME` and `BLYNK_AUTH_TOKEN` set in
`secrets.h`, the meter also pushes to blynk.cloud whenever its router link is up.
Left out, Blynk is not compiled in at all.

| Datastream | Value |
|---|---|
| V0 | Voltage (V) |
| V1 | Current (A) |
| V2 | Power (W) |
| V3 | Energy (kWh) |
| V4 | Running bill (Rs) |
| V5 | Power factor |
| V6 | Frequency (Hz) |

The free plan allows 30,000 messages a month, one per value sent, and locks the
device out for 30 days past that. So `BLYNK_LIVE` in `secrets.h` picks:

- **0 (default):** V2, V3 and V4 every 5 minutes — about 26,000 a month.
- **1 (demo day only):** all seven every 5 s. Uses up the month in about
  6 hours, so set it back to 0 the same day.

A reading the meter does not have (PZEM not answering) is not sent, never sent
as 0.

---

## 14. Pay by UPI QR

**Billing → Pay Last Bill** draws a UPI QR code for the last closed bill:

```
upi://pay?pa=<UPI_VPA>&pn=<UPI_PAYEE_NAME>&am=<total>&cu=INR&tn=Bill%20<date>
```

Any UPI app opens it with the payee and the amount already filled in. The payee
is `UPI_VPA` in `secrets.h`.

The bill is closed from **Billing → Current Bill** by holding SELECT for 1 s, as
on a meter-reading day; the running bill has no QR.

The **dashboard** shows the same QR under *Last bill* (drawn from `/qr`, rows of
`0`/`1`), for paying from another phone, plus a **Pay with a UPI app** link that
opens the UPI app directly on the phone viewing the page. For a demo, use your own UPI ID, and **back out at
the PIN screen rather than paying**.

- **Scan-only.** The meter cannot know whether a payment went through; that
  needs a payment gateway. There is no "paid" state.
- **No UPI ID set** → the screen says so instead of drawing a QR.
- **Encoding:** the payee name and note are percent-encoded, so a name like
  `R&D` cannot break the link. The UPI ID is checked to contain only
  `A-Z a-z 0-9 . - _ @`. A link that doesn't fit its buffer is refused rather
  than truncated, since a truncated link could carry the wrong amount.
- **Size:** low error correction, up to QR version 10, 4-module quiet zone,
  drawn at the largest whole-pixel scale that fits 180 px. A typical link is
  about 100 bytes, which is version 5 at 4 px per module. The note is kept short
  because every extra version shrinks the modules.

---

## 15. Safety

Mains wiring is out of scope for this firmware and this README assumes your rig
is already built and safe. Do not work on the mains side with the circuit
energised, do not rely on the CT's insulation as your only barrier, and do
the entire bench-mode verification on USB power before the rig is ever plugged in.
