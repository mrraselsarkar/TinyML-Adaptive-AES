idf_component_register(
    SRCS
        "main.c"
        "aes_reduced.c"
        "aes_context_key.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_event
        esp_netif
        esp_wifi
        nvs_flash
        lwip
        mbedtls
)