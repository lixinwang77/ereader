idf_component_register(SRCS "ui.c" "ui_menu.c" "ui_transfer.c" "ui_bookmarks.c"
                       INCLUDE_DIRS "include"
                       EMBED_FILES "assets/lockscreen_dbg.bin"
                       REQUIRES gfx font input storage reader transfer power esp_timer heap esp_system)
# Drawing a page walks every glyph; -O2 instead of the project-wide -Og (as
# before the reader code moved out to components/reader).
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
