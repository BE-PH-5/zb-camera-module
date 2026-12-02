#pragma once

// classifier: sends a photo to the server and gets back what kind of waste it is
//
// the server side (API team) isn't decided yet, so on a real board this returns ESP_ERR_NOT_SUPPORTED
// and the camera module reports "server failed" for every photo. that's on purpose: it's honest about
// what's missing instead of making up a class. in qemu the answer is typed into the console

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

typedef struct
{
    uint8_t class_id;       // what the server says it is. the list of classes comes from the API team
    uint8_t confidence_pct; // 0-100
} classify_result_t;

esp_err_t classifier_classify(const uint8_t *jpeg, size_t len, classify_result_t *out);

#if CONFIG_ZB_SIM_CAMERA
// qemu only: what the fake server answers for the next photos, in order (up to 8 queued)
esp_err_t classifier_sim_push(uint8_t class_id, uint8_t confidence_pct);
// qemu only: the next photo's upload fails, like the server being down
esp_err_t classifier_sim_push_fail(void);
#endif
