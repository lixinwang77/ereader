idf_component_register(SRCS "reader.c" "reader_layout.c" "reader_toc.c"
                       INCLUDE_DIRS "include"
                       REQUIRES storage esp_common
                       PRIV_REQUIRES font heap esp_timer esp_app_format esp_system freertos log)
# Pagination walks the whole book (reflow scan included); -O2 instead of the
# project-wide -Og roughly halves it.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
