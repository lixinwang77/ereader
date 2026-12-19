idf_component_register(SRCS "gfx.c"
                       INCLUDE_DIRS "include"
                       REQUIRES epd_driver heap qrcode esp_timer)
# Page render and rotation run on every page turn; -O2 instead of the
# project-wide -Og.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
