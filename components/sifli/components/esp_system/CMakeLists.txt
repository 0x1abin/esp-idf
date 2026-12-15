idf_component_register(SRCS "system.c" "pins.c" "watchdog.c" INCLUDE_DIRS include REQUIRES esp_driver_gpio PRIV_REQUIRES sifli_sdk sifli_board spi_flash esp_timer)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u main" "-Wl,--wrap=time,--wrap=gettimeofday,--wrap=settimeofday")
