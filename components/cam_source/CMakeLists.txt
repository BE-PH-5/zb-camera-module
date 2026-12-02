# cam_source: where photos come from. the real ov2640 through esp32-camera, or (qemu) a jpeg built into the firmware
# test_frame.jpg is always embedded, it's only ~3 KB and it keeps this file free of config checks
idf_component_register(SRCS "cam_source.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES board esp_psram freertos log
                       EMBED_FILES "test_frame.jpg")
