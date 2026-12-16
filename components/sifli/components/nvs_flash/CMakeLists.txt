set(root "$ENV{IDF_PATH}/components/nvs_flash")
set(files nvs_api nvs_cxx_api nvs_item_hash_list nvs_page nvs_pagemanager nvs_storage
          nvs_handle_simple nvs_handle_locked nvs_partition nvs_partition_lookup nvs_partition_manager nvs_types)
list(TRANSFORM files PREPEND "${root}/src/")
list(TRANSFORM files APPEND ".cpp")
idf_component_register(SRCS ${files} lock.cpp security.cpp INCLUDE_DIRS "${root}/include"
                       PRIV_INCLUDE_DIRS private_include "${root}/src" "${root}/private_include" REQUIRES esp_partition)
target_compile_definitions(${COMPONENT_LIB} PRIVATE NVS_CUSTOM_LOCK NVS_NO_ENCRYPTION)
