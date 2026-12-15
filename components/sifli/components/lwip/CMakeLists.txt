idf_component_register(SRCS sockets.c INCLUDE_DIRS include)
target_compile_definitions(${COMPONENT_LIB} PUBLIC LWIP_POSIX_SOCKETS_IO_NAMES=0 LWIP_SOCKET_OFFSET=32)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=read,--wrap=write,--wrap=close,--wrap=fcntl")
