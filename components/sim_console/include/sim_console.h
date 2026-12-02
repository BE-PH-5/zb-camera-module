#pragma once

// sim_console: lets a test (or me typing) drive the fake camera, fake server and fake radio over serial
// only does anything when CONFIG_ZB_SIM_CAMERA is on, which is only for qemu

// snap_cb runs for the "snap" command (grab a photo and print it like capture_photos.py expects)
void sim_console_start(void (*snap_cb)(void));
