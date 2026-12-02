#pragma once

// cam_source: one way to get a photo, whether it comes from the real camera or (qemu) a built in jpeg
// the rest of the firmware only uses these functions, so it can't tell which one it's running on

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

typedef struct
{
    const uint8_t *buf; // the jpeg bytes
    size_t len;
    uint16_t width;
    uint16_t height;
    void *priv; // the driver's frame buffer on a real board, give it back with cam_source_release()
} cam_frame_t;

// turns the camera on and throws away the first few frames so exposure can settle
esp_err_t cam_source_start(void);

// borrows the newest photo. ESP_FAIL if the camera didn't give one
esp_err_t cam_source_grab(cam_frame_t *f);

// hands the photo back, always call it after a grab that worked
void cam_source_release(cam_frame_t *f);

// every jpeg starts with FF D8. if it doesn't, the data lines are probably wired or soldered wrong
bool cam_frame_is_jpeg(const cam_frame_t *f);

#if CONFIG_ZB_SIM_CAMERA
// qemu only: the next n grabs fail like a camera that stopped answering
void cam_source_sim_fail_next(int n);
// qemu only: the next n grabs give 2 bytes that aren't a jpeg, like a bad data line
void cam_source_sim_garbage_next(int n);
#endif
