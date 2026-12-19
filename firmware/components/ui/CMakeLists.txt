idf_component_register(SRCS "ui.c"
                       INCLUDE_DIRS "include"
                       EMBED_FILES "assets/lockscreen_dbg.bin"
                       REQUIRES gfx font input storage transfer power esp_timer heap esp_app_format esp_system)
# Pagination walks the whole book (reflow scan included); -O2 instead of the
# project-wide -Og roughly halves it.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
