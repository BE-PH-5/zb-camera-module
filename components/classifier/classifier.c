// classifier.c: asking the server what's in the photo

#include "classifier.h"

#include "esp_log.h"

static const char *TAG = "classify";

#if CONFIG_ZB_SIM_CAMERA

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// one entry per answer the console queued. fail = true means "server down" for that photo
typedef struct
{
    bool fail;
    classify_result_t res;
} sim_answer_t;

static QueueHandle_t s_answers;

static esp_err_t push(const sim_answer_t *a)
{
    if (s_answers == NULL)
    {
        s_answers = xQueueCreate(8, sizeof(sim_answer_t));
    }
    return xQueueSend(s_answers, a, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t classifier_sim_push(uint8_t class_id, uint8_t confidence_pct)
{
    const sim_answer_t a = {.fail = false, .res = {.class_id = class_id, .confidence_pct = confidence_pct}};
    return push(&a);
}

esp_err_t classifier_sim_push_fail(void)
{
    const sim_answer_t a = {.fail = true};
    return push(&a);
}

esp_err_t classifier_classify(const uint8_t *jpeg, size_t len, classify_result_t *out)
{
    sim_answer_t a;
    // nothing queued acts like a server that never answers
    if (s_answers == NULL || xQueueReceive(s_answers, &a, 0) != pdTRUE)
    {
        ESP_LOGW(TAG, "fake server has no answer queued");
        return ESP_ERR_TIMEOUT;
    }
    if (a.fail)
    {
        ESP_LOGW(TAG, "fake server failed the upload");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "fake server: %u byte photo -> class %u (%u%%)", (unsigned)len, a.res.class_id,
             a.res.confidence_pct);
    *out = a.res;
    return ESP_OK;
}

#else

esp_err_t classifier_classify(const uint8_t *jpeg, size_t len, classify_result_t *out)
{
    // TODO: upload to the server once the API team decides the endpoint and the class list
    (void)jpeg;
    (void)out;
    ESP_LOGW(TAG, "no server yet, %u byte photo not classified", (unsigned)len);
    return ESP_ERR_NOT_SUPPORTED;
}

#endif
