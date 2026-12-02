// sim console for the camera module, same idea as the one in zotbinscore2
//
// commands, one per line:
//   cam fail [n]             the next n photos fail (camera stopped answering), default 1
//   cam garbage [n]          the next n photos aren't a jpeg (bad data line), default 1
//   server <class> <conf>    what the fake server answers for the next photo (queue of up to 8)
//   server fail              the next photo's upload fails
//   snap                     grab a photo and print it as hex, for capture_photos.py
//   link <hex>               a frame "arrived over the radio" from the main controller (the test is the radio)
// every command answers with "SIM ok ..." or "SIM err ..." so a test knows it landed

#include "sim_console.h"
#include "sdkconfig.h"

#if CONFIG_ZB_SIM_CAMERA

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cam_source.h"
#include "classifier.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "zb_link.h"

static void (*s_snap_cb)(void);

static int count_arg(const char *tok)
{
    return tok ? (int)strtol(tok, NULL, 10) : 1;
}

static void handle_line(char *line)
{
    char *cmd = strtok(line, " ");
    if (cmd == NULL)
    {
        return;
    }

    if (strcmp(cmd, "cam") == 0)
    {
        char *what = strtok(NULL, " ");
        char *n = strtok(NULL, " ");
        if (what != NULL && strcmp(what, "fail") == 0)
        {
            cam_source_sim_fail_next(count_arg(n));
            printf("SIM ok cam fail %d\n", count_arg(n));
            return;
        }
        if (what != NULL && strcmp(what, "garbage") == 0)
        {
            cam_source_sim_garbage_next(count_arg(n));
            printf("SIM ok cam garbage %d\n", count_arg(n));
            return;
        }
        printf("SIM err cam needs fail or garbage\n");
        return;
    }

    if (strcmp(cmd, "server") == 0)
    {
        char *a = strtok(NULL, " ");
        char *b = strtok(NULL, " ");
        if (a != NULL && strcmp(a, "fail") == 0)
        {
            printf(classifier_sim_push_fail() == ESP_OK ? "SIM ok server fail\n" : "SIM err server queue full\n");
            return;
        }
        if (a == NULL || b == NULL)
        {
            printf("SIM err server needs <class> <conf> or fail\n");
            return;
        }
        const long cls = strtol(a, NULL, 10);
        const long conf = strtol(b, NULL, 10);
        if (cls < 0 || cls > 255 || conf < 0 || conf > 100)
        {
            printf("SIM err server class 0-255, conf 0-100\n");
            return;
        }
        if (classifier_sim_push((uint8_t)cls, (uint8_t)conf) != ESP_OK)
        {
            printf("SIM err server queue full\n");
            return;
        }
        printf("SIM ok server %ld %ld\n", cls, conf);
        return;
    }

    if (strcmp(cmd, "snap") == 0)
    {
        if (s_snap_cb != NULL)
        {
            s_snap_cb();
        }
        printf("SIM ok snap\n");
        return;
    }

    if (strcmp(cmd, "link") == 0)
    {
        // the reply that matters comes from the link task (a LINK> line), this just says the frame landed
        char *hex = strtok(NULL, " ");
        if (hex == NULL || zb_link_sim_rx_hex(hex) != ESP_OK)
        {
            printf("SIM err link\n");
            return;
        }
        printf("SIM ok link\n");
        return;
    }

    printf("SIM err unknown '%s'\n", cmd);
}

static void sim_console_task(void *arg)
{
    // big enough for "link " plus a full 250 byte frame in hex
    static char line[2 * ZB_LINK_MAX_FRAME + 16];
    printf("SIM ready\n");
    while (fgets(line, sizeof line, stdin) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';
        handle_line(line);
    }
    vTaskDelete(NULL);
}

void sim_console_start(void (*snap_cb)(void))
{
    s_snap_cb = snap_cb;
    // the console has no rx driver by default, so install one and point stdin at it
    uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);
    setvbuf(stdin, NULL, _IONBF, 0);
    xTaskCreate(sim_console_task, "sim_console", 4096, NULL, 4, NULL);
}

#else

void sim_console_start(void (*snap_cb)(void))
{
    (void)snap_cb;
}

#endif
