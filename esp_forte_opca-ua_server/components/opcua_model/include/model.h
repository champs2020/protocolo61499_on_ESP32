#include "open62541.h"

typedef UA_StatusCode (*model_temperature_provider_t)(void *context,
                                                       UA_Float *temperature);

void model_set_temperature_provider(model_temperature_provider_t provider,
                                    void *context);

void
addCurrentTemperatureDataSourceVariable(UA_Server *server);