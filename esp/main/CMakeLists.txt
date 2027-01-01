idf_component_register(SRCS "main.c" "net_profile.c" "identity.c" "station.c" "discovery.c"
    INCLUDE_DIRS "."
    REQUIRES app_update spi_flash esp_app_format esp_https_server esp_http_server esp_wifi esp_event esp_system esp_timer esp_netif
             esp_driver_uart nvs_flash mbedtls lwip lwip_mdns
    EMBED_TXTFILES "index.html")
target_compile_definitions(${COMPONENT_LIB} PRIVATE LWIP_MDNS_RESPONDER=1)
