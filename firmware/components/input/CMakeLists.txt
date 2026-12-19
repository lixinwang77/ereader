idf_component_register(SRCS "input.c" "input_fsm.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio esp_timer)
