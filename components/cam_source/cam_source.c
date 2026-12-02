// cam_source.c: getting a photo
//
// real board: the ov2640 through the esp32-camera driver, same setup as my esp32-cam test
// qemu (CONFIG_ZB_SIM_CAMERA): test_frame.jpg, built into the firmware, comes back every time, unless the
// console told it to fail. the code that uses the photo is the same either way

#include "cam_source.h"

#include "esp_log.h"

static const char *TAG = "cam";

bool cam_frame_is_jpeg(const cam_frame_t *f)
{
    return f->len >= 2 && f->buf[0] == 0xFF && f->buf[1] == 0xD8;
}

#if CONFIG_ZB_SIM_CAMERA

#include "freertos/FreeRTOS.h"

// the linker puts the embedded file between these two symbols (EMBED_FILES in CMakeLists.txt)
extern const uint8_t test_frame_jpg_start[] asm("_binary_test_frame_jpg_start");
extern const uint8_t test_frame_jpg_end[] asm("_binary_test_frame_jpg_end");

static const uint8_t k_garbage[] = {0x00, 0x00}; // what a camera with a dead data line might send
static int s_fail_next;
static int s_garbage_next;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; // console task sets these, camera task reads them

esp_err_t cam_source_start(void)
{
    ESP_LOGI(TAG, "fake camera: test frame, %u bytes", (unsigned)(test_frame_jpg_end - test_frame_jpg_start));
    return ESP_OK;
}

esp_err_t cam_source_grab(cam_frame_t *f)
{
    bool fail = false;
    bool garbage = false;
    portENTER_CRITICAL(&s_mux);
    if (s_fail_next > 0)
    {
        s_fail_next--;
        fail = true;
    }
    else if (s_garbage_next > 0)
    {
        s_garbage_next--;
        garbage = true;
    }
    portEXIT_CRITICAL(&s_mux);

    if (fail)
    {
        return ESP_FAIL;
    }
    f->buf = garbage ? k_garbage : test_frame_jpg_start;
    f->len = garbage ? sizeof(k_garbage) : (size_t)(test_frame_jpg_end - test_frame_jpg_start);
    f->width = 160;
    f->height = 120;
    f->priv = NULL;
    return ESP_OK;
}

void cam_source_release(cam_frame_t *f)
{
    f->buf = NULL;
    f->len = 0;
}

void cam_source_sim_fail_next(int n)
{
    portENTER_CRITICAL(&s_mux);
    s_fail_next = n;
    portEXIT_CRITICAL(&s_mux);
}

void cam_source_sim_garbage_next(int n)
{
    portENTER_CRITICAL(&s_mux);
    s_garbage_next = n;
    portEXIT_CRITICAL(&s_mux);
}

#else

#include "board.h"
#include "esp_camera.h"
#include "esp_psram.h"

#define WARMUP_FRAMES 5 // frames i throw away at the start so auto exposure / white balance can settle

esp_err_t cam_source_start(void)
{
    // same settings as my esp32-cam test, just reading the pins from the board header now
    // "= {0}" zeroes every field first so anything i don't set gets a safe default
    camera_config_t config = {0};

    config.pin_pwdn = CAM_PIN_PWDN;
    config.pin_reset = CAM_PIN_RESET;
    config.pin_xclk = CAM_PIN_XCLK;
    config.pin_sccb_sda = CAM_PIN_SIOD;
    config.pin_sccb_scl = CAM_PIN_SIOC;
    config.pin_d7 = CAM_PIN_D7;
    config.pin_d6 = CAM_PIN_D6;
    config.pin_d5 = CAM_PIN_D5;
    config.pin_d4 = CAM_PIN_D4;
    config.pin_d3 = CAM_PIN_D3;
    config.pin_d2 = CAM_PIN_D2;
    config.pin_d1 = CAM_PIN_D1;
    config.pin_d0 = CAM_PIN_D0;
    config.pin_vsync = CAM_PIN_VSYNC;
    config.pin_href = CAM_PIN_HREF;
    config.pin_pclk = CAM_PIN_PCLK;

    // xclk comes from the ledc (pwm) hardware so it needs a timer and a channel
    config.xclk_freq_hz = CAM_XCLK_FREQ_HZ;
    config.ledc_timer = LEDC_TIMER_0;
    config.ledc_channel = LEDC_CHANNEL_0;

    config.pixel_format = PIXFORMAT_JPEG;  // the camera compresses the picture itself
    config.jpeg_quality = 12;              // 0-63, lower is better quality but a bigger file
    config.grab_mode = CAMERA_GRAB_LATEST; // a photo request wants what's in front of the camera now
    if (esp_psram_is_initialized())
    {
        config.frame_size = FRAMESIZE_SVGA; // 800x600
        config.fb_location = CAMERA_FB_IN_PSRAM;
        config.fb_count = 2;
    }
    else
    {
        ESP_LOGE(TAG, "no psram found, this board should have it, check the module (using 320x240 for now)");
        config.frame_size = FRAMESIZE_QVGA; // 320x240 fits in internal ram
        config.fb_location = CAMERA_FB_IN_DRAM;
        config.fb_count = 1;
    }

    // starts xclk, finds the camera over sccb (ov2640 id is 0x26), writes its setup registers, sets up dma
    const esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "camera init failed: %s (check sccb wiring, xclk and camera power)", esp_err_to_name(err));
        return err;
    }
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor == NULL)
    {
        ESP_LOGE(TAG, "camera started but i couldn't get the sensor handle");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "camera on (%s), sensor PID 0x%02x", BOARD_NAME, sensor->id.PID);

    // first frames after power up come out too dark or green, so throw a few away
    for (int i = 0; i < WARMUP_FRAMES; i++)
    {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb != NULL)
        {
            esp_camera_fb_return(fb);
        }
    }
    return ESP_OK;
}

esp_err_t cam_source_grab(cam_frame_t *f)
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb == NULL)
    {
        return ESP_FAIL;
    }
    f->buf = fb->buf;
    f->len = fb->len;
    f->width = (uint16_t)fb->width;
    f->height = (uint16_t)fb->height;
    f->priv = fb;
    return ESP_OK;
}

void cam_source_release(cam_frame_t *f)
{
    if (f->priv != NULL)
    {
        esp_camera_fb_return((camera_fb_t *)f->priv); // after this the buffer belongs to the driver again
    }
    f->priv = NULL;
    f->buf = NULL;
    f->len = 0;
}

#endif
