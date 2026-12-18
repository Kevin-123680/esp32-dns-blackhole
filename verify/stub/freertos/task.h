#ifndef FREERTOS_TASK_STUB_H
#define FREERTOS_TASK_STUB_H
#include "freertos/FreeRTOS.h"
TickType_t xTaskGetTickCount(void);
int xTaskCreatePinnedToCore(void (*fn)(void *), const char *n, uint32_t st,
			    void *arg, unsigned pr, TaskHandle_t *h, int core);
#endif
