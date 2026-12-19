idf_component_register(SRCS "epd_driver.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio esp_driver_spi esp_timer)
# Encode and frame packing run on every page turn; -O2 instead of -Og.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
