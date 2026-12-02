idf_component_register(SRCS "main.cpp"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES board cam_source classifier zb_link sim_console
                                     nvs_flash esp_netif esp_event esp_timer freertos log)
