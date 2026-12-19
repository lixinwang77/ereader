idf_component_register(SRCS "power.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_hw_support esp_system esp_driver_gpio esp_rom esp_adc esp_timer)
