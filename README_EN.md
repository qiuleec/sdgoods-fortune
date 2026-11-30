[![中文](https://img.shields.io/badge/lang-中文-red)](README.md) [![English](https://img.shields.io/badge/lang-English-blue)](README_EN.md)

# Fortune · FORTUNE

> A "shake to draw a fortune" app for the SDGOODS electronic badge. **Shake it → the slip flips over → your fortune appears**, with a short rising arpeggio.

[![Platform: Apache-2.0](https://img.shields.io/badge/platform-Apache--2.0-blue.svg)](LICENSE)
[![Apps: Apache-2.0](https://img.shields.io/badge/apps-Apache--2.0-blue.svg)](LICENSING.md)

---

## What it is

A palm-sized badge with a 360×360 round screen normally shows a **face-down fortune slip** (red card, gold border, a single 「签」 glyph in the middle). Shake it for two seconds and the slip flips over, expands into a reading card, and reveals your fortune:

| Idle · face-down slip | Drawn · "Great Fortune" |
|---|---|
| ![Idle](screenshot/app-idle.jpg) | ![Drawn](screenshot/app-drawn.jpg) |

There are **100 fortunes** in three tiers; the same one never comes up twice in a row:

| Tier | English tag | Count | Example verse |
|---|---|---|---|
| Great Fortune | GREAT FORTUNE | 25 | 万事顺遂 · 心想事成 |
| Good Fortune | GOOD FORTUNE | 33 | 贵人相助 · 水到渠成 |
| Steady Luck | STEADY LUCK | 42 | 行稳致远 · 安之若素 |

The `No.01`–`No.100` printed at the bottom of the card is a **fixed slip number bound to the verse** — the same slip always carries the same number, like a numbered bamboo stick in a real fortune tube. The numbers are hard-coded in the `k_fortunes` table (from `ui_fortune.c:103`), not randomised per draw.

(The verses themselves are Chinese — this is a Chinese fortune-telling app.)

---

## How to use it

| Action | Effect |
|---|---|
| Shake the badge (2 s cumulative) | Draw: the slip sways, flips, expands into the reading, plays a four-note arpeggio |
| Tap the screen | Draw directly (handy for a demo or when you can't shake) |
| Shake again | Fold the slip back and start over |
| Power key (one short press) | Drawn state → back to idle; idle state → leave the app (returns to launcher in multi-app mode) |
| Swipe down from the top | Opens the platform's control center (volume / brightness / battery / about / power) |

Shake detection uses the on-board **QMI8658** six-axis IMU. **The bias must be removed per axis:** at rest the three axes differ (measured x≈-10 / y≈+17 / z≈-1 dps) while the *magnitude* stays around 36 — comparing the raw magnitude against a threshold makes the card "shake" while sitting still, and subtracting a single magnitude-level bias does nothing either (a single shaking axis barely changes the magnitude). After per-axis subtraction the net angular rate uses a **14/7 dps hysteresis** with a 350 ms gap reset.

---

## Hardware and toolchain

| Item | Requirement |
|---|---|
| Device | SDGOODS electronic badge (ESP32-S3-R8, 8 MB PSRAM, 32 MB flash, 360×360 ST77916 round LCD, CST816 touch, QMI8658 IMU) |
| ESP-IDF | **v5.5.x** (verified on v5.5.4) |
| Target | `esp32s3` |
| On-screen text | ASCII only (`SHAKE TO DRAW` / `SHAKE AGAIN`); only the fortune verses use the Chinese subset font |

The Chinese verses use a **subset font**: `main/fonts/fortune_cn_22.c` bakes in the **448 glyphs** used by these 100 verses (plus ASCII), and `fortune_cn_26.c` only holds the three tier-label glyphs plus the 「签」 on the slip back. **If you change a verse you must regenerate the font**, otherwise you get tofu boxes — the exact generation arguments are recorded in the `Opts:` header of both font files.

---

## Build and flash

Set up the toolchain first per [`docs/ENVIRONMENT.md`](docs/ENVIRONMENT.md) (Python ≥ 3.8, ESP-IDF 5.5.x), then:

```bash
python tools/check_env.py            # environment self-check; run this first
tools/build.sh                       # build (default build_pub)
tools/build.sh -B build_fortune      # build into another directory (don't rm -rf the old one)
tools/build.sh flash                 # build + flash (bootloader from platform/prebuilt)
tools/pack_app.py -i build_fortune/FORTUNE.bin -o dist   # pack a store-ready app image
```

**Windows note:** `components/sdgoods_launcher/tools/gen_app_info.py` is invoked by ninja as a bare `python3`, and on Windows `python3` is often hijacked by the Microsoft Store stub (`Python was not found`). Either put a real Python 3.x first on PATH without the Store alias, or drop a `python3.cmd` shim into the build directory that forwards to the real interpreter and prepend that directory to PATH.

Flashing writes only the app partition (bootloader and partition table come from the official prebuilts in `platform/prebuilt/`):

```bash
python -m esptool --chip esp32s3 -p <port> -b 115200 \
  --before default_reset --after hard_reset write_flash \
  0x0 platform/prebuilt/bootloader.bin \
  0x8000 platform/prebuilt/partition-table.bin \
  0x10000 build_fortune/FORTUNE.bin
```

Real-device screenshots (the badge streams the LVGL framebuffer over USB-Serial-JTAG):

```bash
python tools/screenshot_recv.py -p <port> --caps          # query capabilities first
python tools/screenshot_recv.py -p <port> -n 1 -t -o shot.jpg
```

---

## Layout

```
main/
├── apps/
│   ├── ui_fortune.c        # ★ the app: state machine, shake detection, flip animation, rendering
│   ├── ui_fortune.h
│   ├── apps_registry.c     # app registration + power-key "one level back" hook
│   └── app_template.c      # template for new apps
├── fonts/
│   ├── fortune_cn_22.c     # verse subset font (22 px, two verse lines)
│   └── fortune_cn_26.c     # verse subset font (26 px, the tier label)
├── patches/                # LVGL trim patches, applied idempotently at configure time
└── CMakeLists.txt          # SRCS list wires up the app and fonts
components/                 # platform layer: drivers, LVGL port, touch, audio, shell, fonts (don't modify)
components/sdgoods_launcher/# platform layer: multi-app launcher + control center (don't modify)
platform/                   # ★ platform-managed: partition table and prebuilt bootloader
tools/                      # check_env / build / gen_fonts / screenshot_recv / pack_app ...
docs/                       # environment, build, architecture, app SDK, publishing
```

---

## Implementation notes

- **Shake detection**: `ui_fortune.c` reads `sdgoods_hw_gyro()` every 20 ms and **subtracts the calibrated per-axis bias** before taking the magnitude; ≥14 dps (confirmed over 2 samples) enters "shaking", <7 dps leaves it. Once cumulative shake time reaches `SHAKE_HOLD_MS` (2000 ms) the fortune is drawn; a pause longer than `SHAKE_GAP_MS` (350 ms) resets progress. The footer shows live progress such as `SHAKING 42%`.
- **Bias calibration**: the first 600 ms after opening the app only samples (no judging); afterwards the bias tracks slowly (alpha 0.03, τ≈0.7 s at 50 Hz) while idle and freezes while shaking. It is recalibrated on every entry, since the badge may be lying differently.
- **Quiet before re-drawing**: after a fortune appears, the badge must stay quiet for 600 ms (net rate <7 dps) before the next shake is armed — otherwise putting your hand back on the magnet would pull the card away.
- **Flip animation**: the slip's width goes `120 → 224` and height `200 → 224` via LVGL `lv_anim`; `on_shrink_ready()` renders the verse and fires the chime.
- **Centering**: `apply_card_size()` clears `translate_x` at the end — `lv_obj_align()` does **not** clear style translations, so without it the residual sway offset leaks into the drawn card and looks off-centre.
- **No accidental redraw**: in `ST_DONE` only the offset is reset and the sway driver stops, so a light nudge after the card appears doesn't fold it away.
- **Sound**: `sdgoods_audio_sfx_chime()` — a G5→B5→D6→G6 arpeggio (sine plus second harmonic) reusing the platform's amplifier on/off sequence to avoid pops.

---

## Relationship to upstream

This project was derived from [SDGOODS/SDGOODS-ESP32S3](https://github.com/SDGOODS/SDGOODS-ESP32S3) (v1.0.49, commit `dae4676`) with `tools/new_app_project.py` as a **single-app firmware**: it boots straight into the fortune app, with no home screen, demos or launcher. The platform layer (`components/`, `platform/`) is untouched; all changes live under `main/`.

What was added or changed:

- New `main/apps/ui_fortune.c/.h` (the app) and `main/fonts/fortune_cn_22/26.c` (verse subset fonts)
- `main/apps/apps_registry.c` registers Fortune as the only app and **re-adds the power-key "one level back" hook** (`sdgoods_set_power_short_handler`) — derived projects don't get it by default, and without it one press of the power key exits the app *and* blanks the screen
- Home navigation points at this app; `ui_fortune_close()` goes through `sdgoods_multi_app_exit_to_launcher()` in multi-app mode instead of spinning in place

---

## License and trademark

Platform and app layers are released under **Apache-2.0**: free for commercial and non-commercial use, modification and closed-source redistribution (see [LICENSE](LICENSE), [LICENSING.md](LICENSING.md)).

> [!IMPORTANT]
> The code license **does not cover trademarks**. The names and marks SDGOODS, 谷仓 and 谷仓次元屏 are not licensed (see [TRADEMARK.md](TRADEMARK.md)).

Third-party components and fonts are attributed in [NOTICE](NOTICE).

---

## Acknowledgements

- [LVGL](https://lvgl.io/) · [ESP-IDF](https://github.com/espressif/esp-idf) · [Noto Sans SC](https://github.com/notofonts/noto-cjk) · [Source Han Sans](https://github.com/adobe-fonts/source-han-sans) · [gifdec](https://github.com/lecram/gifdec)
- Upstream base project: [SDGOODS/SDGOODS-ESP32S3](https://github.com/SDGOODS/SDGOODS-ESP32S3) (© SDGOODS)
