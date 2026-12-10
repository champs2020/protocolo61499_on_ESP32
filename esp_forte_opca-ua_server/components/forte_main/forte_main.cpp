#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"


#include "esp_log.h"
#include "esp_heap_caps.h"


#include "forteinit.h"
#include "forte_Init.h"

// No topo do seu forte_main.cpp, após os includes
extern "C" void* __wrap_memcpy(void* dest, const void* src, size_t n) {
    return memcpy(dest, src, n);
}
static const char *const TAG = "MAIN";

extern "C" {
void forte_main(void);
void wifi_init_sta(void);
}



static uint8_t ucParameterToPass;
TaskHandle_t xHandle = NULL;
static size_t forte_heap_before_task_create;
#define FORTE_TASK_STACK_SIZE 10000

void MyForteTask(void *pvParameters)
{
    size_t heap_at_task_entry = esp_get_free_heap_size();
    ESP_LOGI(TAG,
             "FORTE task allocation: stack=%u bytes; heap delta at entry=%ld bytes "
             "(approx., includes stack, TCB, and allocator overhead)",
             (unsigned int)FORTE_TASK_STACK_SIZE,
             (long)forte_heap_before_task_create - (long)heap_at_task_entry);
    ESP_LOGI(TAG, "Executing forte...");

    forteGlobalInitialize();
    TForteInstance forteInstance = 0;
    int resultForte = forteStartInstanceGeneric(0, 0, &forteInstance);
    UBaseType_t stackUnused = uxTaskGetStackHighWaterMark(NULL);
    ESP_LOGI(TAG,
             "FORTE stack after startup: allocated=%u peak_used=%u minimum_free=%u bytes",
             (unsigned int)FORTE_TASK_STACK_SIZE,
             (unsigned int)(FORTE_TASK_STACK_SIZE - stackUnused),
             (unsigned int)stackUnused);
    if (FORTE_OK == resultForte)
    {
        ESP_LOGI(TAG,"OK %d , Could start forte\n", resultForte);
        forteJoinInstance(forteInstance);
    }
    else
    {
         ESP_LOGE(TAG,"Error %d: Couldn't start forte\n", resultForte);
    }
    forteGlobalDeinitialize();
    vTaskDelete(NULL);
}


void forte_main(void)
{
    forte_heap_before_task_create = esp_get_free_heap_size();
    xTaskCreate( MyForteTask, "MY_FORTE", FORTE_TASK_STACK_SIZE, &ucParameterToPass, tskIDLE_PRIORITY, &xHandle );
     
    configASSERT(xHandle);
}

void vApplicationMallocFailedHook____()
{
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGE(TAG, "vApplicationMallocFailedHook");
    }
}

void vApplicationStackOverflowHook____(TaskHandle_t xTask, char *pcTaskName)
{
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGE(TAG, "vApplicationStackOverflowHook");
    }
}


enum E_MsgLevel {
  E_INFO,
  E_WARNING,
  E_ERROR,
  E_DEBUG,
  E_TRACE
};

static const char *const FTAG = "forte";


//TODO !!!
// if Forte is to DEBUG and ESP-IDF to Info,
// DEBUG Information gets lost.

/*! \brief print the given log message with the error level and a time stamp
 *
 * @param pa_ecLevel the message's log level
 * @param pa_acMessage the message to log
 */
void printLogMessage(E_MsgLevel paLevel, char * const paMessage)
{
	size_t strlen0 = strlen(paMessage);
	size_t strlen1 = strlen0 - 1;

	if (paMessage[strlen1] == '\n') {
		paMessage[strlen1]  = '\0';
	}



	switch (paLevel)
	{
	case E_INFO:
	    ESP_LOGI(FTAG, "%s", paMessage);
		break;
	case E_WARNING:
	    ESP_LOGW(FTAG, "%s", paMessage);
		break;
	case E_ERROR:
	    ESP_LOGE(FTAG, "%s", paMessage);
		break;
	case E_DEBUG:
	    ESP_LOGI(FTAG, "%s", paMessage); //TODO find a better way.
		break;
	case E_TRACE:
	    ESP_LOGI(FTAG, "%s", paMessage); //TODO find a better way.
		break;
	}





}

