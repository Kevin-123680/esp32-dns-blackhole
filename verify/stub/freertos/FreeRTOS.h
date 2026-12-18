#ifndef FREERTOS_STUB_H
#define FREERTOS_STUB_H
#include <stdint.h>
#define portTICK_PERIOD_MS 1
typedef uint32_t TickType_t;
typedef void *TaskHandle_t;
#define pdPASS	1
#endif
