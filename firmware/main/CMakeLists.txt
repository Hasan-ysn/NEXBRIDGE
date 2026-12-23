idf_component_register(
    SRCS "main.c" "identity_pool.c" "identity_dynamic.c" "network_store.c"
    EMBED_TXTFILES "web/index.html"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_tinyusb cjson led_strip esp_wifi esp_netif esp_http_server esp_app_format esp_partition esp_timer lwip nvs_flash
)

if(NB11_DIAG_FIXED_MAC_AB)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE NB11_DIAG_FIXED_MAC_AB=1)
endif()
