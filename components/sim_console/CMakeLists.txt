idf_component_register(SRCS "sim_console.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES cam_source classifier zb_link esp_driver_uart vfs freertos log)
