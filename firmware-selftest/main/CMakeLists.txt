idf_component_register(SRCS "selftest.c"
                       PRIV_REQUIRES driver esp_adc fatfs sdmmc esp_wifi esp_netif esp_event
                                     nvs_flash esp_psram spi_flash)
