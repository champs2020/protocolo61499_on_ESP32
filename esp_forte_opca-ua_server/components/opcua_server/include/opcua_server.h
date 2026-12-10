#ifndef OPCUA_SERVER_H
#define OPCUA_SERVER_H

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t opcua_server_start(bool *already_running);
esp_err_t opcua_server_stop(void);

#ifdef __cplusplus
}
#endif

#endif
