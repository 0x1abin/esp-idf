set(_CMAKE_TOOLCHAIN_PREFIX arm-none-eabi-)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_SYSTEM_PROCESSOR arm)
include($ENV{IDF_PATH}/tools/cmake/toolchain.cmake)
set(abi -mtune=cortex-m33 -march=armv8-m.main+dsp+fp+cdecp1 -mthumb
        -mfpu=fpv5-sp-d16 -mfloat-abi=hard -funsigned-char -fshort-enums -fshort-wchar)
if(IDF_TOOLCHAIN_BUILD_DIR)
    idf_toolchain_add_flags(COMPILE_OPTIONS ${abi} LINK_OPTIONS ${abi})
endif()
