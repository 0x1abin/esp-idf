idf_component_register(SRCS sd.c INCLUDE_DIRS include REQUIRES esp_driver_gpio vfs PRIV_REQUIRES sifli_sdk sifli_board)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mmcsd_change")
