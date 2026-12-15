set(root "$ENV{IDF_PATH}/components/esp_timer")
idf_component_register(SRCS timer.c "${root}/src/esp_timer.c" "${root}/src/esp_timer_init.c"
    INCLUDE_DIRS "${root}/include" include PRIV_INCLUDE_DIRS "${root}/private_include" private
    PRIV_REQUIRES sifli_sdk)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_timer_init_include_func")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-type-limits)
