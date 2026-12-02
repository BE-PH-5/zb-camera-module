#pragma once

// the zotbins camera module (esp32-s3 + camera), from the meeting block diagram
// the board isn't designed yet, so there are no pins. a real build stops here on purpose so nobody
// flashes made up pins. the qemu build doesn't need pins (fake camera), so it skips this
// when the pins exist: fill in the same CAM_PIN_* names as board_esp32cam.h, add the esp32-s3 pin
// rules to the checks in main.cpp, and delete the #error

#define BOARD_NAME "ZotBins camera module (ESP32-S3)"

#include "sdkconfig.h"

#if !CONFIG_ZB_SIM_CAMERA
#error "camera module pins aren't decided yet, ask the electrical lead, then fill in board_cam_s3.h"
#endif
