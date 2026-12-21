idf_component_register(
    SRCS "transfer.c" "captive.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_wifi
        esp_netif
        lwip
        esp_event
        esp_http_server
        esp_timer
        storage
        espressif__cjson
)

# The 传书 page has one source, web/index.html. The build gzips it (Python, so no
# gzip binary is needed) and embeds the result; transfer.c serves it with
# Content-Encoding: gzip (73 KB -> ~20 KB over SoftAP).
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    get_filename_component(web_index "${COMPONENT_DIR}/../../../web/index.html" ABSOLUTE)
    get_filename_component(gzip_tool "${COMPONENT_DIR}/../../../tools/gzip_file.py" ABSOLUTE)
    set(index_gz "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")
    idf_build_get_property(python PYTHON)

    add_custom_command(
        OUTPUT "${index_gz}"
        COMMAND "${python}" "${gzip_tool}" "${web_index}" "${index_gz}"
        DEPENDS "${web_index}" "${gzip_tool}"
        COMMENT "Compressing web/index.html for the transfer page"
        VERBATIM)
    add_custom_target(transfer_index_gz DEPENDS "${index_gz}")
    target_add_binary_data(${COMPONENT_LIB} "${index_gz}" BINARY DEPENDS transfer_index_gz)
endif()
