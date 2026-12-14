idf_component_register(
    SRCS "model.c"
    INCLUDE_DIRS "include"
    REQUIRES DHT22 log open62541lib
)
