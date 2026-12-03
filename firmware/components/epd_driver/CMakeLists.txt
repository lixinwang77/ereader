idf_component_register(SRCS "epd_driver.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio esp_driver_spi esp_timer)

# Optional: idf.py -DEPD_INIT_CANDIDATE=11 build  (overrides source default)
if(DEFINED EPD_INIT_CANDIDATE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE EPD_INIT_CANDIDATE=${EPD_INIT_CANDIDATE})
endif()
