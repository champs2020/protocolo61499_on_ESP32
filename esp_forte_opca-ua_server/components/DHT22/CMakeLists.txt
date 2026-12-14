idf_component_register(
    SRCS "DHT22.c"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_rom log
)
component_compile_options(-Wno-error=format= -Wno-format)