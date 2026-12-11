#pragma once
// Host shim of the FreeRTOS parts the S21 backend uses. 1 tick = 1 ms.
#include <cassert>
#include <cstdint>

typedef uint32_t TickType_t;
typedef int      BaseType_t;
typedef unsigned UBaseType_t;
typedef void    *QueueHandle_t;
typedef void    *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define configASSERT(x) assert(x)

TickType_t    xTaskGetTickCount();
void          vTaskDelay(TickType_t ticks);
BaseType_t    xTaskCreate(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *);
QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize);
BaseType_t    xQueueSend(QueueHandle_t, const void *, TickType_t);
BaseType_t    xQueueReceive(QueueHandle_t, void *, TickType_t);
