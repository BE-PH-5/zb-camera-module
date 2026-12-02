# ZotBins camera module

[![qemu-tests](https://github.com/BE-PH-5/zb-camera-module/actions/workflows/qemu-tests.yml/badge.svg)](https://github.com/BE-PH-5/zb-camera-module/actions/workflows/qemu-tests.yml)

This repo runs the firmware for the ZotBins camera module (ESP32-S3 + camera) on an emulated ESP32-S3 in QEMU, with a fake camera, a fake server and a fake radio, and tests it on every push. A second test runs it next to the main controller firmware ([my ZotBinsCore2 fork](https://github.com/BE-PH-5/ZotbinsCore2-QEMU-Test)) and passes frames between the two boards like the radio would.

It started from my camera test code (branches `ben-esp32cam-test` and `ben-zotbins-board-camera` on zotbins/ZotbinsCore), which got real photos off an AI-Thinker ESP32-CAM.

## What the module does

From the meeting block diagram: the camera module talks to the main controller over ESP-NOW and sends photos to the server over Wi-Fi. The flow below is my assumption until Chad confirms it:

1. The main controller counts an item and sends `PHOTO_REQ(item)`
2. I ack it right away
3. Take a photo and check it's really a JPEG
4. Send it to the server and get back what kind of waste it is
5. Send `RESULT(item, class)` back, resending until the main controller acks it

## How it's split up

Each piece can change without touching the others:

| Part | Real board | QEMU |
|---|---|---|
| `components/board` | Pins for the picked board, one header per board | Not needed |
| `components/cam_source` | OV2640 through esp32-camera | `test_frame.jpg` built into the firmware |
| `components/classifier` | Not written yet, no server API decided, so every photo comes back "server failed" | Answer typed into the console |
| `components/zb_link` | ESP-NOW | Frames as `LINK> <hex>` lines, the test is the radio |
| `components/sim_console` | Does nothing | Reads the test's commands |
| `main/main.cpp` | Same code in both: acks, photo, classify, result, resends | |

`components/zb_link` and `zb_link_proto.py` are the same as in the ZotBinsCore2 fork. Change both copies together: the two-board CI job diffs them against the fork and fails if they drifted. Adding a message type doesn't need a version bump (old firmware drops types it doesn't know). Changing an existing message does: bump `ZB_LINK_VERSION`, and a board then drops frames from the other version instead of misreading them.

Why it's built this way, and what other projects do the same (Espressif's pytest + QEMU, Zephyr's emulators, Renode's wireless medium, Espressif's own ack/resend advice for ESP-NOW), is in the fork's `docs/qemu-sim.md` under "Why I did it this way".

## Running it in QEMU

In the ESP-IDF terminal (ESP-IDF PowerShell on Windows), in the repo folder:

```
idf.py "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.qemu" set-target esp32s3
idf.py build
pip install "pytest-embedded-idf~=2.0" "pytest-embedded-qemu~=2.0"
pytest pytest_camera_sim.py --embedded-services idf,qemu --app-path . -v
```

You should get `5 passed` in about 15 seconds. Keep the whole `-D` argument in quotes, otherwise PowerShell can mangle it and `sdkconfig.qemu` gets skipped.

One thing I found: an ESP32-S3 build hangs in QEMU right after the `sleep_gpio` boot lines if the USB serial/JTAG secondary console is on, because QEMU doesn't emulate that USB device. `sdkconfig.qemu` turns it off (`CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`). The real board can keep it.

Console commands, in case you want to type them yourself:

- `cam fail [n]` / `cam garbage [n]`: the next n photos fail, or come back as 2 bytes that aren't a JPEG
- `server <class> <conf>` / `server fail`: what the fake server answers for the next photo
- `snap`: print a photo as hex, the same way `tools/capture_photos.py` expects
- `link <hex>`: a frame arrives over the radio

## Both boards together

Put this repo and the ZotBinsCore2 fork (branch `qemu-sim`) next to each other, build the fork for QEMU first (see its `docs/qemu-sim.md`), then from this repo:

```
pytest pytest_two_boards.py --embedded-services "idf,qemu|idf,qemu" --app-path "../zbcore2|." -v
```

`../zbcore2` is wherever your ZotBinsCore2 folder is. You should get `3 passed` in about 25 seconds. It starts two QEMUs (ESP32 and ESP32-S3), and the test passes each `LINK>` frame from one to the other, or drops or doubles it on purpose.

## What the tests check

| Test | What it checks |
|---|---|
| Snap matches the test frame | The photo printed over serial, put back together by `capture_photos.py`, is byte for byte the JPEG in the firmware |
| Request, ack, result | A photo request gets acked, and the result has the item, the server's class and confidence, and the photo size. The result is resent until acked |
| Resent request, one photo | The same request arriving twice gets acked twice but only one photo and one result |
| Camera and server failures | No photo, a photo that isn't a JPEG, a failed upload and no server answer each send the right failure status, and the module keeps going |
| Result resent until acked | A lost result is resent with the same seq. If the main controller never answers, it gives up after 3 tries and still handles the next request |
| Two boards: photo and class | An item through the beam on main ends with main logging the class from the camera module |
| Two boards: lost and doubled frames | A lost request gets resent, a doubled one doesn't cause a second photo, and a doubled ack is harmless |
| Two boards: camera offline, then back | Main gives up on item 1 but still counts it, and item 2 works once the camera module answers again |

I planted bugs one at a time to make sure these catch something: taking a photo for every copy of a request, a resent result getting a new seq, and bumping the format version on only this side. Each one failed a test.

## Building for the ESP32-CAM bench board

```
idf.py set-target esp32
idf.py build flash monitor
```

`set-target esp32` picks the ESP32-CAM board profile. To see the photos on your laptop, turn on `ZB_CAM_PRINT_PHOTOS` in menuconfig and run `python tools/capture_photos.py COM3`. The pins are checked when it compiles: for example, putting SIOD on GPIO36 (input only, like the main board files had) stops the build with "sccb pins have to be able to output".

An ESP32-S3 real-board build stops on purpose with "camera module pins aren't decided yet". There are no S3 module pins yet, and I didn't want made-up pins to be flashable.

## When things change

| Change | Where | What catches a mistake |
|---|---|---|
| Camera module pins decided | `components/board/include/board_cam_s3.h`, plus the ESP32-S3 pin rules in `main.cpp` | Pin checks at compile time, the CI build |
| Camera stays on the main board instead | A new board header and one Kconfig entry | Same |
| Server API decided | `components/classifier/classifier.c` | The QEMU tests keep using the fake server |
| Main controller should wait for the class | `camera_link.c` in the fork | The two-board tests |
| Frame format changes | `zb_link` in both repos, bump the version | The two-board test, if only one side changed |
| Peer MAC, Wi-Fi channel | `CONFIG_ZB_LINK_PEER_MAC`, Wi-Fi setup | Hardware only |

## What this doesn't cover

- **The real camera.** Image quality, the data lines and the OV2640 actually answering need hardware. My ESP32-CAM test covered that for the bench board.
- **ESP-NOW and Wi-Fi.** QEMU has no radio. The ESP-NOW code is only built, not run. Both boards being on the same Wi-Fi channel, pairing and range are hardware tests.
- **The server.** There's no API yet, so a real board reports "server failed" for every photo on purpose.
- **Saving photos.** The camera re-implementation doc's goal includes storing images in non-volatile memory. That isn't here yet, because the new plan sends photos to the server. If the team still wants it, it goes in `handle_item()` in `main.cpp`, right after the JPEG check and before the frame is released.
- **Changes from my tested code.** I moved the camera grab mode to `CAMERA_GRAB_LATEST`, so a photo request gets what's in front of the camera now instead of an older buffered frame. That hasn't run on hardware yet. The code also uses the team's clang-format style now (same `.clang-format` as ZotBinsCore2).

## If someone else picks this up

- The repo is on my account (BE-PH-5). If the team wants it under the zotbins organization, GitHub's repo transfer keeps the history, and old links redirect. Then update `ZBC2_REPO` in `.github/workflows/qemu-tests.yml` and the links in this README.
- Tested with ESP-IDF 5.5.1 and 6.1.1 (QEMU tests, two-board tests and the ESP32-CAM build all pass on both), Espressif QEMU `esp_develop_9.2.2_20260417`, pytest-embedded 2.9.3, clang-format 18.
- Everything QEMU-only is behind `CONFIG_ZB_SIM_CAMERA` and `CONFIG_ZB_LINK_SIM`, set in `sdkconfig.qemu`. A real-board build never touches it.

## Questions I still have

1. Does camera module firmware exist anywhere else yet, or is this the start of it? Do we still want photos saved on the module (the re-implementation doc's non-volatile memory goal)?
2. Is the request, ack, then result flow right? Does the main controller need the class before the item moves on (servos)?
3. What pins and PSRAM does the ESP32-S3 module use?
4. Will both boards join the same Wi-Fi access point, and how should they pair for ESP-NOW?
5. What's the server API and the list of classes?
