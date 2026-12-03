idf_component_register(
    SRCS "transfer.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_http_server
        json
        storage
    EMBED_TXTFILES "www/index.html"
)
