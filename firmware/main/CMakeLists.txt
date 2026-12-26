get_filename_component(ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
file(GLOB_RECURSE POS_SRC ${ROOT}/core/src/*.cpp ${ROOT}/ui/*.cpp ${ROOT}/apps/*.cpp ${ROOT}/assets/generated/*.c)
idf_component_register(
  SRCS main.cpp hal_esp32.cpp board_io.cpp ${POS_SRC}
  INCLUDE_DIRS . ${ROOT} ${ROOT}/core/include ${ROOT}/hardware/include ${ROOT}/ui ${ROOT}/assets/generated ${ROOT}/apps
  PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_timer esp_lcd esp_adc app_update fatfs sdmmc
                esp_driver_spi esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_driver_gpio esp_driver_sdmmc
                mbedtls json lwip esp_partition spi_flash esp_psram espcoredump)
# Same nesting limit as the simulator: parsing is recursive and stacks are small.
idf_component_get_property(json_lib json COMPONENT_LIB)
target_compile_definitions(${json_lib} PRIVATE CJSON_NESTING_LIMIT=32)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
