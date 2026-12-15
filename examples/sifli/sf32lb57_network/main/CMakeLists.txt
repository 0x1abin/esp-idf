set(certs "$ENV{IDF_PATH}/examples/protocols/https_request/main")
idf_component_register(SRCS main.c
    PRIV_REQUIRES esp_wifi esp_netif esp_http_client esp-tls esp_driver_spi fatfs esp_event mbedtls lwip
    EMBED_TXTFILES "${certs}/server_root_cert.pem" "${certs}/local_server_cert.pem")
