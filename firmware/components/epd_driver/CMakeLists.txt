idf_component_register(SRCS "epd_driver.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio esp_driver_spi esp_timer)
# Encode and frame packing run on every page turn; -O2 instead of -Og.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)

# Optional: idf.py -DEPD_INIT_CANDIDATE=11 build  (overrides source default)
if(DEFINED EPD_INIT_CANDIDATE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE EPD_INIT_CANDIDATE=${EPD_INIT_CANDIDATE})
endif()
