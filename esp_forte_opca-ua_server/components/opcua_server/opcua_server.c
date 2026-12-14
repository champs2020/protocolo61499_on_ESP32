#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_heap_caps.h"
#include "esp_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "open62541.h"
#include "dht22_model.h"
#include "opcua_server.h"

#define TAG "OPCUA_SERVER"
#define SNTP_TAG "SNTP"
#define OPCUA_TASK_STACK_SIZE 6144
#define OPCUA_STOP_TIMEOUT_MS 30000

typedef enum
{
    OPCUA_STATE_STOPPED,
    OPCUA_STATE_STARTING,
    OPCUA_STATE_RUNNING,
    OPCUA_STATE_STOPPING
} opcua_lifecycle_state_t;

static size_t opcua_heap_before_task_create;
static portMUX_TYPE opcua_state_mux = portMUX_INITIALIZER_UNLOCKED;
static opcua_lifecycle_state_t opcua_state = OPCUA_STATE_STOPPED;
static TaskHandle_t opcua_task_handle;
static SemaphoreHandle_t opcua_task_stopped;
static unsigned int opcua_start_references;

static void
time_sync_notification_cb(struct timeval *tv)
{
    struct tm local_time;
    if (tv == NULL || localtime_r(&tv->tv_sec, &local_time) == NULL)
    {
        ESP_LOGE(SNTP_TAG, "System time synchronized, but local time conversion failed");
        return;
    }

    ESP_LOGI(SNTP_TAG,
             "System time synchronized; Paraiba local time (UTC-03:00): "
             "%04d-%02d-%02d %02d:%02d:%02d",
             local_time.tm_year + 1900, local_time.tm_mon + 1,
             local_time.tm_mday, local_time.tm_hour, local_time.tm_min,
             local_time.tm_sec);
}

static bool
synchronize_time(void)
{
    bool timezone_configured = setenv("TZ", "BRT3", 1) == 0;
    if (!timezone_configured)
    {
        ESP_LOGE(SNTP_TAG, "Failed to set Paraiba timezone (UTC-03:00)");
    }
    else
    {
        tzset();
        ESP_LOGI(SNTP_TAG, "Local timezone set to Paraiba (UTC-03:00)");
    }

    if (!esp_sntp_enabled())
    {
        ESP_LOGI(SNTP_TAG, "Starting SNTP time synchronization");
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_setservername(1, "time.google.com");
        sntp_set_time_sync_notification_cb(time_sync_notification_cb);
        esp_sntp_init();
    }
    else
    {
        ESP_LOGI(SNTP_TAG, "SNTP is already running");
    }

    for (int retry = 1;
         sntp_get_sync_status() == SNTP_SYNC_STATUS_RESET && retry <= 10;
         ++retry)
    {
        ESP_LOGI(SNTP_TAG, "Waiting for time synchronization (%d/10)", retry);
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_ERROR_CHECK(esp_task_wdt_reset());
    }

    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    ESP_LOGI(SNTP_TAG,
             "%s: %04d-%02d-%02d %02d:%02d:%02d",
             timezone_configured ? "Local time in Paraiba (UTC-03:00)"
                                 : "Local time (timezone unchanged)",
             timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
             timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    return timeinfo.tm_year > (2016 - 1900);
}

static void
opcua_server_task(void *arg)
{
    (void)arg;
    UA_Server *server = NULL;
    UA_ServerConfig *serverConfig;
    UA_StatusCode status;
    bool watchdog_added = false;
    bool server_started = false;

    size_t heap_at_task_entry = esp_get_free_heap_size();
    ESP_LOGI(TAG,
             "Task allocation: stack=%u bytes; heap delta at entry=%ld bytes "
             "(approx., includes stack, TCB, and allocator overhead)",
             (unsigned int)OPCUA_TASK_STACK_SIZE,
             (long)opcua_heap_before_task_create - (long)heap_at_task_entry);
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    watchdog_added = true;

    if (!synchronize_time())
        ESP_LOGW(SNTP_TAG, "Time synchronization failed; starting with current system time");

    if (ulTaskNotifyTake(pdTRUE, 0) != 0)
        goto cleanup;

    ESP_LOGI(TAG, "Free heap before UA_Server_new: %lu bytes",
             (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG, "Largest free block before UA_Server_new: %lu bytes",
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    server = UA_Server_new();
    if (server == NULL)
    {
        ESP_LOGE(TAG, "Failed to create OPC UA server");
        goto cleanup;
    }

    serverConfig = UA_Server_getConfig(server);
    status = UA_ServerConfig_setMinimalCustomBuffer(
        serverConfig, 4840, NULL, 8192, 8192);
    if (status != UA_STATUSCODE_GOOD)
    {
        ESP_LOGE(TAG, "Failed to configure OPC UA server: 0x%08lx",
                 (unsigned long)status);
        goto cleanup;
    }

    serverConfig->maxSecureChannels = 1;
    serverConfig->maxSessions = 1;
    serverConfig->maxSubscriptions = 1;
    serverConfig->maxSubscriptionsPerSession = 1;

    ESP_LOGI(TAG, "Free heap after OPC UA configuration: %lu bytes",
             (unsigned long)esp_get_free_heap_size());

    addCurrentTemperatureDataSourceVariable(server);

    status = UA_Server_run_startup(server);
    if (status != UA_STATUSCODE_GOOD)
    {
        ESP_LOGE(TAG, "Failed to start OPC UA server: 0x%08lx",
                 (unsigned long)status);
        goto cleanup;
    }
    server_started = true;

    ESP_LOGI(TAG, "OPC UA temperature server listening on port 4840");
    TickType_t lastHeapLog = xTaskGetTickCount();
    while (ulTaskNotifyTake(pdTRUE, 0) == 0)
    {
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        UA_Server_run_iterate(server, false);
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)) != 0)
            break;

        TickType_t now = xTaskGetTickCount();
        if ((now - lastHeapLog) >= pdMS_TO_TICKS(3000))
        {
            UBaseType_t stackUnused = uxTaskGetStackHighWaterMark(NULL);
            ESP_LOGI(TAG,
                     "Heap: free=%lu largest=%lu minimum=%lu bytes; "
                     "OPC UA stack: allocated=%u peak_used=%u minimum_free=%u bytes",
                     (unsigned long)esp_get_free_heap_size(),
                     (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                     (unsigned long)esp_get_minimum_free_heap_size(),
                     (unsigned int)OPCUA_TASK_STACK_SIZE,
                     (unsigned int)(OPCUA_TASK_STACK_SIZE - stackUnused),
                     (unsigned int)stackUnused);
            lastHeapLog = now;
        }
    }

cleanup:
    if (server_started)
    {
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        status = UA_Server_run_shutdown(server);
        if (status != UA_STATUSCODE_GOOD)
            ESP_LOGE(TAG, "OPC UA shutdown failed: 0x%08lx", (unsigned long)status);
    }
    if (server != NULL)
        UA_Server_delete(server);
    if (watchdog_added)
        ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));

    if (xSemaphoreGive(opcua_task_stopped) != pdTRUE)
        ESP_LOGE(TAG, "Failed to signal OPC UA task completion");
    vTaskDelete(NULL);
}

esp_err_t
opcua_server_start(bool *already_running)
{
    bool check_existing_task = false;
    bool was_stopping = false;
    if (already_running == NULL)
        return ESP_ERR_INVALID_ARG;
    *already_running = false;

    portENTER_CRITICAL(&opcua_state_mux);
    if (opcua_state == OPCUA_STATE_RUNNING)
    {
        opcua_state = OPCUA_STATE_STARTING;
        check_existing_task = true;
    }
    else if (opcua_state == OPCUA_STATE_STOPPED)
    {
        opcua_state = OPCUA_STATE_STARTING;
    }
    else if (opcua_state == OPCUA_STATE_STOPPING)
    {
        opcua_state = OPCUA_STATE_STARTING;
        check_existing_task = true;
        was_stopping = true;
    }
    else
    {
        portEXIT_CRITICAL(&opcua_state_mux);
        return ESP_ERR_INVALID_STATE;
    }
    portEXIT_CRITICAL(&opcua_state_mux);

    if (check_existing_task && xSemaphoreTake(opcua_task_stopped, 0) != pdTRUE)
    {
        portENTER_CRITICAL(&opcua_state_mux);
        opcua_state = was_stopping ? OPCUA_STATE_STOPPING : OPCUA_STATE_RUNNING;
        if (!was_stopping)
            ++opcua_start_references;
        portEXIT_CRITICAL(&opcua_state_mux);
        if (was_stopping)
            return ESP_ERR_INVALID_STATE;
        *already_running = true;
        ESP_LOGI(TAG, "OPC UA server is already running");
        return ESP_OK;
    }

    if (check_existing_task)
    {
        portENTER_CRITICAL(&opcua_state_mux);
        opcua_task_handle = NULL;
        opcua_start_references = 0;
        opcua_state = OPCUA_STATE_STARTING;
        portEXIT_CRITICAL(&opcua_state_mux);
    }

    if (opcua_task_stopped == NULL)
    {
        opcua_task_stopped = xSemaphoreCreateBinary();
        if (opcua_task_stopped == NULL)
        {
            portENTER_CRITICAL(&opcua_state_mux);
            opcua_state = OPCUA_STATE_STOPPED;
            portEXIT_CRITICAL(&opcua_state_mux);
            return ESP_ERR_NO_MEM;
        }
    }
    else
    {
        xSemaphoreTake(opcua_task_stopped, 0);
    }

    opcua_heap_before_task_create = esp_get_free_heap_size();
    BaseType_t result = xTaskCreatePinnedToCore(
        opcua_server_task, "opcua_server", OPCUA_TASK_STACK_SIZE, NULL, 10,
        &opcua_task_handle, 1);
    if (result != pdPASS)
    {
        portENTER_CRITICAL(&opcua_state_mux);
        opcua_task_handle = NULL;
        opcua_state = OPCUA_STATE_STOPPED;
        portEXIT_CRITICAL(&opcua_state_mux);
        return ESP_ERR_NO_MEM;
    }

    portENTER_CRITICAL(&opcua_state_mux);
    opcua_start_references = 1;
    opcua_state = OPCUA_STATE_RUNNING;
    portEXIT_CRITICAL(&opcua_state_mux);
    return ESP_OK;
}

esp_err_t
opcua_server_stop(void)
{
    TaskHandle_t task = NULL;
    bool request_stop = false;
    bool completed;

    portENTER_CRITICAL(&opcua_state_mux);
    if (opcua_state == OPCUA_STATE_STOPPED)
    {
        portEXIT_CRITICAL(&opcua_state_mux);
        return ESP_OK;
    }
    if (opcua_state == OPCUA_STATE_STARTING)
    {
        portEXIT_CRITICAL(&opcua_state_mux);
        return ESP_ERR_INVALID_STATE;
    }
    if (opcua_state == OPCUA_STATE_RUNNING)
    {
        if (opcua_start_references > 1)
        {
            --opcua_start_references;
            portEXIT_CRITICAL(&opcua_state_mux);
            return ESP_OK;
        }
        opcua_start_references = 0;
        opcua_state = OPCUA_STATE_STOPPING;
        request_stop = true;
    }
    task = opcua_task_handle;
    portEXIT_CRITICAL(&opcua_state_mux);

    if (task == NULL)
        return ESP_ERR_INVALID_STATE;

    completed = xSemaphoreTake(opcua_task_stopped, 0) == pdTRUE;
    if (request_stop && !completed)
        xTaskNotifyGive(task);

    if (!completed &&
        xSemaphoreTake(opcua_task_stopped,
                       pdMS_TO_TICKS(OPCUA_STOP_TIMEOUT_MS)) != pdTRUE)
    {
        ESP_LOGE(TAG, "Timed out waiting for OPC UA task to stop");
        return ESP_ERR_TIMEOUT;
    }

    portENTER_CRITICAL(&opcua_state_mux);
    opcua_task_handle = NULL;
    opcua_state = OPCUA_STATE_STOPPED;
    opcua_start_references = 0;
    portEXIT_CRITICAL(&opcua_state_mux);
    ESP_LOGI(TAG, "OPC UA server stopped");
    return ESP_OK;
}
