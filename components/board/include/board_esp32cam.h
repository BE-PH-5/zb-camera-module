#pragma once

// AI-Thinker ESP32-CAM, the bench board i got real photos from (ESP-IDF 6.1, Nov 2026)
// pins are the same ones from my ben-esp32cam-test branch, which matched the AI-Thinker pinout
// -1 means not connected to the esp32

#define BOARD_NAME "AI-Thinker ESP32-CAM"

#define CAM_PIN_PWDN 32  // camera power down, the driver pulls it low to turn the camera on
#define CAM_PIN_RESET -1 // reset isn't on a gpio on this board
#define CAM_PIN_XCLK 0   // clock the esp32 sends the camera
#define CAM_PIN_SIOD 26  // sccb data (basically i2c), sets the camera registers
#define CAM_PIN_SIOC 27  // sccb clock
#define CAM_PIN_D7 35    // d0-d7 are the 8 pixel data lines, the driver's d0 is the camera's Y2
#define CAM_PIN_D6 34    // 34-39 are input only on the esp32, fine since data only comes in
#define CAM_PIN_D5 39
#define CAM_PIN_D4 36
#define CAM_PIN_D3 21
#define CAM_PIN_D2 19
#define CAM_PIN_D1 18
#define CAM_PIN_D0 5
#define CAM_PIN_VSYNC 25 // goes high at the start of each frame
#define CAM_PIN_HREF 23  // high while a row of pixels is valid
#define CAM_PIN_PCLK 22  // pixel clock, one byte per tick

#define CAM_XCLK_FREQ_HZ 8000000 // 8 MHz, what i tested with. the ov2640 datasheet gives 6 MHz min, 24 MHz typical
