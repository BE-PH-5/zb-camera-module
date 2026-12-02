#pragma once

// board.h: pulls in the pin header for the board picked in menuconfig (ZotBins camera board)
// everything that needs a pin includes this, never a board header directly

#include "sdkconfig.h"

#if CONFIG_ZB_BOARD_ESP32CAM
#include "board_esp32cam.h"
#elif CONFIG_ZB_BOARD_CAM_S3
#include "board_cam_s3.h"
#else
#error "no board picked, run idf.py menuconfig -> ZotBins camera board"
#endif
