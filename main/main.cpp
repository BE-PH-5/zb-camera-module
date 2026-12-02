// main.cpp: zotbins camera module firmware
//
// what this board does (from the meeting block diagram, the flow is my assumption until chad confirms it):
//   1. the main controller counts an item and sends PHOTO_REQ(item) over esp-now
//   2. i ack it right away, so the main controller knows i'm on it
//   3. take a photo, check it's really a jpeg
//   4. send it to the server over wi-fi and get back what kind of waste it is
//   5. send RESULT(item, class) back, resend it until the main controller acks it
//
// what's real and what's faked in qemu:
//   - camera: real ov2640 on a board, a jpeg built into the firmware in qemu (cam_source)
//   - server: not written yet on a real board (no API decided), typed into the console in qemu (classifier)
//   - radio: esp-now on a board, the console in qemu with the test passing frames along (zb_link)
//   everything in this file runs the same in both

#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "nvs_flash.h"

// my components are plain c (zb_link is shared with zotbinscore2), so their names need c linkage here
extern "C"
{
#include "cam_source.h"
#include "classifier.h"
#include "sim_console.h"
#include "zb_link.h"
}
#include "board.h"

static const char *TAG = "camera";

// ---------- pin checks ----------
// these run when the code compiles, so a pin number that breaks an esp32 rule stops the build
// they don't prove the board is wired right (that's the schematic check), they catch typos and bad pins
// (the checks come from my esp32-cam test code. they would have caught the old main board files putting
// SIOD/SIOC on input only gpio36/39)
#if !CONFIG_ZB_SIM_CAMERA
#if CONFIG_IDF_TARGET_ESP32

// is this a real esp32 gpio that i'm allowed to use
static constexpr bool gpio_ok(int p)
{
    // the esp32 has no gpio 20, 24 or 28-31, and 6-11 (flash) and 16/17 (psram) are taken
    bool exists = p >= 0 && p <= 39 && p != 20 && p != 24 && !(p >= 28 && p <= 31);
    bool reserved = (p >= 6 && p <= 11) || p == 16 || p == 17;
    return exists && !reserved;
}

// can this pin drive an output (34-39 are input only)
static constexpr bool gpio_can_output(int p)
{
    return gpio_ok(p) && p < 34;
}

// no two camera signals on the same gpio
static constexpr bool pins_all_different()
{
    const int pins[] = {CAM_PIN_XCLK, CAM_PIN_SIOD, CAM_PIN_SIOC, CAM_PIN_D0, CAM_PIN_D1,
                        CAM_PIN_D2, CAM_PIN_D3, CAM_PIN_D4, CAM_PIN_D5, CAM_PIN_D6,
                        CAM_PIN_D7, CAM_PIN_VSYNC, CAM_PIN_HREF, CAM_PIN_PCLK};
    const int count = sizeof(pins) / sizeof(pins[0]);
    for (int i = 0; i < count; i++)
    {
        for (int j = i + 1; j < count; j++)
        {
            if (pins[i] == pins[j])
            {
                return false;
            }
        }
    }
    return true;
}

static_assert(gpio_can_output(CAM_PIN_XCLK), "xclk has to be a pin that can output");
static_assert(gpio_can_output(CAM_PIN_SIOD) && gpio_can_output(CAM_PIN_SIOC), "sccb pins have to be able to output");
static_assert(gpio_ok(CAM_PIN_D0) && gpio_ok(CAM_PIN_D1) && gpio_ok(CAM_PIN_D2) && gpio_ok(CAM_PIN_D3) &&
                  gpio_ok(CAM_PIN_D4) && gpio_ok(CAM_PIN_D5) && gpio_ok(CAM_PIN_D6) && gpio_ok(CAM_PIN_D7),
              "a data pin is not a usable gpio");
static_assert(gpio_ok(CAM_PIN_VSYNC) && gpio_ok(CAM_PIN_HREF) && gpio_ok(CAM_PIN_PCLK),
              "vsync, href or pclk is not a usable gpio");
static_assert(pins_all_different(), "two camera signals are on the same gpio");

#else
#error "pin checks only know the esp32 rules so far, add the esp32-s3 ones (datasheet gpio table) with the s3 pins"
#endif
#endif

// ---------- sending photos over serial ----------
// same as my esp32-cam test so capture_photos.py still works: hex text between JPEG_START and JPEG_END
// hex because the serial port is text, raw bytes get messed up on the way (a newline byte turns into 2)
static const size_t HEX_BYTES_PER_LINE = 48;     // 96 hex chars per line
static const uint32_t LINES_BETWEEN_PAUSES = 32; // pause 1 tick every 32 lines so the watchdog doesn't go off

static void send_jpeg_over_serial(const cam_frame_t *f, uint32_t photo_num)
{
    static const char hex[] = "0123456789abcdef";
    char line[2 * HEX_BYTES_PER_LINE + 1];
    uint32_t lines_sent = 0;

    printf("\nJPEG_START %lu %u\n", (unsigned long)photo_num, (unsigned)f->len);
    for (size_t i = 0; i < f->len; i += HEX_BYTES_PER_LINE)
    {
        size_t n = (f->len - i < HEX_BYTES_PER_LINE) ? (f->len - i) : HEX_BYTES_PER_LINE;
        for (size_t j = 0; j < n; j++)
        {
            line[2 * j] = hex[f->buf[i + j] >> 4];
            line[2 * j + 1] = hex[f->buf[i + j] & 0x0F];
        }
        line[2 * n] = '\0';
        printf("%s\n", line);
        if (++lines_sent % LINES_BETWEEN_PAUSES == 0)
        {
            fflush(stdout);
            vTaskDelay(1);
        }
    }
    printf("JPEG_END\n");
    fflush(stdout);
}

static uint32_t s_photo_num; // numbers the photos printed over serial, for the file names on my laptop

static void snap(void)
{
    cam_frame_t f;
    if (cam_source_grab(&f) != ESP_OK)
    {
        ESP_LOGE(TAG, "snap: no photo from the camera");
        return;
    }
    send_jpeg_over_serial(&f, ++s_photo_num);
    cam_source_release(&f);
}

// ---------- talking to the main controller ----------

static QueueHandle_t s_jobs; // item numbers waiting for a photo
static QueueHandle_t s_acks; // acked seq numbers from the main controller

// the last photo request, so a resend of it gets acked again but doesn't take a second photo
static uint16_t s_last_req_seq;
static uint32_t s_last_req_item;
static int64_t s_last_req_us;
// after 10 s the same seq + item counts as a new request (the main controller may have rebooted)
static const int64_t RESEND_WINDOW_US = 10 * 1000 * 1000;

static void send_ack(uint16_t seq)
{
    zb_msg_t ack = {};
    ack.type = ZB_MSG_ACK;
    ack.ack.acked_seq = seq;
    zb_link_send(&ack);
}

// runs in the link's task for every good frame from the main controller
static void on_msg(const zb_msg_t *m)
{
    if (m->type == ZB_MSG_ACK)
    {
        xQueueSend(s_acks, &m->ack.acked_seq, 0);
        return;
    }
    if (m->type != ZB_MSG_PHOTO_REQ)
    {
        ESP_LOGW(TAG, "ignored a type %u frame", m->type);
        return;
    }

    send_ack(m->seq); // ack first, even for a resend: the first ack might be the thing that got lost

    const int64_t now = esp_timer_get_time();
    const uint32_t item = m->photo_req.item;
    if (m->seq == s_last_req_seq && item == s_last_req_item && now - s_last_req_us < RESEND_WINDOW_US)
    {
        ESP_LOGI(TAG, "item %lu request came in again, already on it", (unsigned long)item);
        return;
    }
    s_last_req_seq = m->seq;
    s_last_req_item = item;
    s_last_req_us = now;

    ESP_LOGI(TAG, "item %lu photo requested", (unsigned long)item); // logged before queueing so it prints first
    if (xQueueSend(s_jobs, &item, 0) != pdTRUE)
    {
        ESP_LOGE(TAG, "item %lu dropped, too many photos waiting", (unsigned long)item);
    }
}

// sends a result and waits for the main controller's ack, resending with the same seq
static void send_result(zb_msg_t *res)
{
    for (int attempt = 1; attempt <= CONFIG_ZB_CAM_TRIES; attempt++)
    {
        xQueueReset(s_acks); // throw away late acks for older results
        if (zb_link_send(res) != ESP_OK)
        {
            ESP_LOGE(TAG, "item %lu result didn't send", (unsigned long)res->result.item);
            return;
        }
        // elapsed time with unsigned subtraction, so it still works when the tick count wraps
        const TickType_t start = xTaskGetTickCount();
        const TickType_t wait = pdMS_TO_TICKS(CONFIG_ZB_CAM_ACK_TIMEOUT_MS);
        uint16_t seq;
        TickType_t waited;
        while ((waited = xTaskGetTickCount() - start) < wait && xQueueReceive(s_acks, &seq, wait - waited) == pdTRUE)
        {
            if (seq == res->seq)
            {
                ESP_LOGI(TAG, "item %lu result acked (try %d)", (unsigned long)res->result.item, attempt);
                return;
            }
        }
        ESP_LOGW(TAG, "item %lu result: no ack on try %d of %d", (unsigned long)res->result.item, attempt,
                 CONFIG_ZB_CAM_TRIES);
    }
    ESP_LOGE(TAG, "item %lu result never acked, main controller isn't answering", (unsigned long)res->result.item);
}

// takes the photo for one item and works out what goes in the RESULT
static void handle_item(uint32_t item, zb_result_t *out)
{
    out->item = item;
    out->status = ZB_RESULT_CAMERA_FAIL;

    cam_frame_t f;
    if (cam_source_grab(&f) != ESP_OK)
    {
        ESP_LOGE(TAG, "item %lu no photo, the camera didn't give one", (unsigned long)item);
        return;
    }
    if (!cam_frame_is_jpeg(&f))
    {
        // bad start bytes means the data lines are probably wired or soldered wrong
        ESP_LOGE(TAG, "item %lu photo is not a jpeg (starts with %02x %02x), check data lines D0-D7",
                 (unsigned long)item, f.len > 0 ? f.buf[0] : 0, f.len > 1 ? f.buf[1] : 0);
        cam_source_release(&f);
        return;
    }
    ESP_LOGI(TAG, "item %lu photo %ux%u, %u bytes", (unsigned long)item, f.width, f.height, (unsigned)f.len);
    out->jpeg_bytes = (uint32_t)f.len;
#if CONFIG_ZB_CAM_PRINT_PHOTOS
    send_jpeg_over_serial(&f, ++s_photo_num); // before release, after that the buffer is the driver's again
#endif

    classify_result_t c;
    const esp_err_t err = classifier_classify(f.buf, f.len, &c);
    cam_source_release(&f);
    if (err != ESP_OK)
    {
        out->status = ZB_RESULT_SERVER_FAIL;
        return;
    }
    out->status = ZB_RESULT_OK;
    out->class_id = c.class_id;
    out->confidence_pct = c.confidence_pct;
}

static void camera_task(void *arg)
{
    uint32_t item;
    for (;;)
    {
        if (xQueueReceive(s_jobs, &item, portMAX_DELAY) != pdTRUE)
        {
            continue;
        }
        zb_msg_t res = {};
        res.type = ZB_MSG_RESULT;
        handle_item(item, &res.result);
        send_result(&res);
    }
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "camera module starting (%s)", BOARD_NAME);

    // wi-fi (and so esp-now) needs nvs, the netif layer and the default event loop
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // a dead camera doesn't stop the board: the main controller still gets "camera failed" for each item,
    // which tells it more than silence would
    if (cam_source_start() != ESP_OK)
    {
        ESP_LOGE(TAG, "camera didn't start, every photo request will come back as camera failed");
    }

    s_jobs = xQueueCreate(4, sizeof(uint32_t));
    s_acks = xQueueCreate(4, sizeof(uint16_t));
    ESP_ERROR_CHECK(s_jobs && s_acks ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(zb_link_start(on_msg));

    // 4096 bytes, printf needs a decent amount of stack
    xTaskCreate(camera_task, "camera_task", 4096, nullptr, 5, nullptr);

    // qemu only: fake camera, server and radio from the console (does nothing on a real board)
    sim_console_start(snap);
    ESP_LOGI(TAG, "ready");
}
