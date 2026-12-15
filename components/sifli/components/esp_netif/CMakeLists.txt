idf_component_register(SRCS netif.c sntp.c INCLUDE_DIRS include "$ENV{IDF_PATH}/components/esp_netif/include" REQUIRES esp_event lwip PRIV_REQUIRES sifli_sdk)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=dhcp_start")
