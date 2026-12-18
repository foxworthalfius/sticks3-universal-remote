# M5StickS3 Universal IR Remote

Turn an [M5Stack StickS3](https://shop.m5stack.com/products/m5sticks3-esp32s3-mini-iot-dev-kit)
(ESP32-S3) into a self-contained, screen-driven **universal infrared remote** for up to three
devices. No phone, no cloud, no voice assistant — the puck learns each remote's buttons on-device
and replays them from a simple button UI.

This repository is the **implementation plan and UI specification**, plus a **buildable PlatformIO /
Arduino firmware** (`src/main.cpp`) that implements the learning and sending flow. The hardware is
already proven for IR by M5's own `m5sticks3 ir_nec` example.

## Build (PlatformIO)

The firmware lives in `src/main.cpp` (Arduino framework + `M5Unified` + `IRremoteESP8266`).

```bash
pio run -e m5stack-sticks3                 # compile
pio run -e m5stack-sticks3 -t upload       # flash over USB
```

In **VS Code**: install the PlatformIO IDE extension → open this folder → select the
`m5stack-sticks3` environment → **Build** / **Upload** from the taskbar. The ESP32-S3 toolchain and
the two libraries are fetched automatically on the first build.

---

## 1. Goal

- Learn the IR codes of **three** remotes, one button at a time, on the puck itself.
- Present a screen UI: a **Train** mode first, then a **section per remote**.
- A remote becomes **usable** only after its buttons are learned.
- No voice assistant. IR remote only.

## 2. Hardware map

| Function | Pin | Source |
|---|---|---|
| IR **transmit** (LED) | GPIO **46** | M5 `m5sticks3 ir_nec` example |
| IR **receive** (demod) | GPIO **42** | M5 `m5sticks3 ir_nec` example |
| Display ST7789P3 135×240 SPI | CS 41 · SCLK 40 · MOSI 39 · DC 45 · RST 21 · BL 38 | M5 KB |
| Button A | GPIO **37** | M5 KB |
| Button B | GPIO **39** | M5 KB |
| Power key | on PMIC (separate) | M5 KB |

> **⚠ Verify the button pins against the schematic before the first flash.** The M5 knowledge base
> lists BtnA 37 / BtnB 39, but the display MOSI is also reported as 39 and third-party `m5stick_ha_voice`
> maps its two buttons to GPIO 11 / 12. Reconcile this one fact against the board (or a schematic net
> read) before burning firmware — it is the single most likely bring-up trap.

- IR carrier: **38 kHz** (configurable 30–60 kHz), ESP32-S3 **RMT** peripheral (TX and RX).
- Display is a plain SPI panel (not touch). **All UI interaction is via the two buttons.**

## 3. Architecture

Arduino (PlatformIO) firmware, three cooperating subsystems:

1. **IR receiver** (`IRrecv`, GPIO 42) — decodes standard protocols (NEC, Sony, RC5, RC6, Samsung,
   Panasonic, JVC) and captures raw timings during training.
2. **IR transmitter** (`IRsend`, GPIO 46) — replays stored codes at 38 kHz.
3. **UI state machine + display** (ST7789P3) — drives the screens below from the two buttons.

Code storage: **NVS via the `Preferences` library**, one key per learned button (see §5).

```text
        ┌──────────────────────────────────────────────┐
        │                StickS3 (ESP32-S3)             │
        │                                              │
        │  BtnA ──► nav state machine ──► display       │
        │  BtnB ──►  (prev/next/select/back)            │
        │                                              │
        │  remote_receiver (G42) ◄── IR (learn)         │
        │  remote_transmitter (G46) ──► IR (send)       │
        │                                              │
        │  preferences (NVS)  ◄──►  learned codes       │
        └──────────────────────────────────────────────┘
```

## 4. Data model

Three slots, each holding a name, a set of buttons, and a `complete` flag.

```
remotes: [
  { slot: 1, name: "TV",        complete: true,
    buttons: [ { name: "Power", proto: "nec", code: "0x10EF5FA0", repeat: 1 },
                { name: "Vol+",  proto: "raw", code: "9000,-4500,...", repeat: 1 }, ... ] },
  { slot: 2, name: "Soundbar",  complete: false, buttons: [...] },
  { slot: 3, name: "AC",        complete: false, buttons: [...] },
]
```

- Codes are stored **decoded** when the protocol is known (`proto` + `code`), and as **raw
  microsecond timings** when it is not (`proto: raw`), so any 38 kHz remote works.
- `repeat` = how many times to send the frame (NEC volume/hold semantics).

NVS key layout (one key per value, so no single key exceeds the NVS string limit):

```
cfg.remote.<n>.name      string
cfg.remote.<n>.complete  int (0/1)
cfg.remote.<n>.<btn>.proto   string
cfg.remote.<n>.<btn>.code    string
cfg.remote.<n>.<btn>.repeat  int
```

## 5. Button set (training template)

Training walks a fixed, per-remote button list. The same list is the remote's "section" UI.
A remote is marked **complete** when its **Power** button is learned (the minimum to be usable);
the user can also mark it done early.

```
Power  Vol+  Vol-  Chan+  Chan-  Mute  Input  OK
Up     Down  Left  Right  Menu   Back  Home   Play
Pause  Stop  REW   FF     0–9    Info  Exit   Red/Green/Yellow/Blue
```

## 6. UI specification (135 × 240 portrait, 2 buttons)

### Button scheme (no touchscreen)

| Press | Action |
|---|---|
| BtnA short | previous / up |
| BtnB short | next / down |
| BtnB **long** (≥800 ms) | select / confirm / **send** |
| BtnA **long** (≥800 ms) | back |

### Screen 1 — Home (mode select)

```
┌──────────────────┐
│  IR REMOTE        │
│  ──────────────── │
│   ● Train         │
│   ● Remote 1: TV  │   (name + ✓ if complete)
│   ● Remote 2: --  │
│   ● Remote 3: --  │
│                   │
│  A up   B down    │
│  holdB select     │
└──────────────────┘
```

- `Train` always on top. `Remote n` entries show their name and a ✓ once `complete`.
- Selecting an incomplete remote jumps to **Train** for that slot first.

### Screen 2 — Train (learning)

```
┌──────────────────┐
│  TRAIN  R1: TV    │
│  Button: Power    │   (3/28 done)
│  ──────────────── │
│  Point the remote │
│  at the puck and  │
│  press the button │
│                   │
│  ● waiting…       │
│  ● captured ✓     │
│    NEC 10EF 5FA0  │
│                   │
│  A prev  B next   │
│  holdB re-capture │
│  holdA exit       │
└──────────────────┘
```

Flow: walk the button list → for each, show "waiting…" → on capture show the decoded code (or
`RAW 68` for raw) → auto-advance to the next button. `holdB` re-captures the current one,
`holdA` exits and writes the `complete` flag if Power is present.

### Screen 3 — Remote section (use mode)

```
┌──────────────────┐
│  R1: TV     ✓     │
│  ──────────────── │
│   ● Power         │
│     Vol+          │
│     Vol-          │
│     Chan+         │
│     Mute          │
│                   │
│  A up   B down    │
│  holdB = SEND     │
│  holdA = back     │
└──────────────────┘
```

- Only learned buttons are listed (unlearned ones are dimmed or omitted).
- `holdB` on a highlighted button transmits its code (with the stored `repeat`).

### Screen 4 — Send feedback (transient toast, ~700 ms)

```
┌──────────────────┐
│                   │
│      SENT         │
│      Power        │
│                   │
└──────────────────┘
```

### Navigation graph

```
Home ──► Train ──► (per-button capture loop) ──► Home
  │
  └──► Remote 1/2/3 ──► (button list) ──► SEND toast
```

## 7. Learning workflow (state machine)

```
IDLE → TRAIN_SELECT_SLOT → TRAIN_SELECT_BUTTON → TRAIN_WAIT
       → TRAIN_CAPTURED (show code) → (auto) next button
       → TRAIN_DONE (set complete) → IDLE

USE  → REMOTE_SELECT → BUTTON_LIST → SEND → (toast) → BUTTON_LIST
```

- Capture via `IRrecv.decode()` — store the decoded protocol/value/bits, or the raw timings when
  the protocol is unknown.
- Debounce duplicate frames: accept a code only if it differs from the previous capture by more
  than the protocol's repeat gap, or the user re-presses.
- `M5.Speaker.end()` equivalent is unnecessary here (no speaker in this firmware).

## 8. Source structure

```
src/main.cpp     — firmware: IR capture/send, NVS storage, two-button UI state machine
platformio.ini   — PlatformIO build config (m5stack-sticks3, Arduino, M5Unified + IRremoteESP8266)
```

- `M5Unified` drives the display and buttons; `IRremoteESP8266` does IR RX on GPIO 42 and TX on
  GPIO 46 (decoded protocols plus raw-timing fallback).
- Codes persist in NVS (`Preferences`, namespace `irremote`), one key per learned button.
- The display/button pins are from the M5 KB and **must be reconciled** (§2) before the first flash.

## 9. Build & flash

```bash
pio run -e m5stack-sticks3 -t upload    # compile + flash over USB
pio run -e m5stack-sticks3 -t monitor   # serial console
```

- Console is USB-Serial-JTAG (the StickS3 has no UART bridge chip).
- After a host-side software reset the board can land in download mode — `pio run -t upload` usually
  recovers; otherwise `esptool.py --after watchdog_reset read_mac` or a hardware RST clears it.

## 10. Milestones

1. **M1 — pins + skeleton boots.** Display clears to a test pattern; both buttons log presses.
2. **M2 — learn one button.** `remote_receiver` decodes a NEC remote; code persists in NVS across
   reboot.
3. **M3 — send one button.** `remote_transmitter` replays it and the target device reacts.
4. **M4 — UI state machine.** Home / Train / Remote-section screens with the two-button scheme.
5. **M5 — full flow.** Train three remotes, mark complete, use each from its section.

## 11. Risks & open questions

- **Button-pin ambiguity** (§2) — resolve before M1.
- **38 kHz band only.** Non-38 kHz remotes (B&O 455 kHz, some 56 kHz) won't decode; the carrier is
  configurable for TX but the receiver's bandpass is fixed.
- **NVS capacity.** 3 remotes × ~30 buttons ≈ 3–5 KB of keyed NVS. If it overflows, move to
  LittleFS JSON behind a small custom component.
- **Stateful AC frames.** AC units send the whole state per press; raw capture replays exactly what
  was recorded — capture each state you want, not just "temp up".
- **Repeats.** Held keys need repeat frames; store a `repeat` count and re-transmit accordingly.
- **UI ergonomics with two buttons.** The long/short press scheme above is the working assumption;
  it may need tuning once hardware is in hand.
