/*
 * stats.c -- 计数器, 一分钟打一行
 */

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp32-hal-log.h"
#include "esp_system.h"
#include "stats.h"
#include "dns.h"

static volatile uint32_t g_c[ST_MAX];
static uint32_t g_t0;

void stats_inc(int k)
{
	if (k >= 0 && k < ST_MAX)
		g_c[k]++;
}

void stats_dump(void)
{
	uint32_t t = g_c[ST_TOTAL], b = g_c[ST_BLOCK];

	ESP_LOGI("stat", "q=%u blk=%u(%u%%) cache=%u fwd=%u err=%u heap=%u%s",
		 (unsigned)t, (unsigned)b,
		 t ? (unsigned)((uint64_t)b * 100 / t) : 0,
		 (unsigned)g_c[ST_CACHE], (unsigned)g_c[ST_FWD],
		 (unsigned)g_c[ST_ERR],
		 (unsigned)esp_get_free_heap_size(),
		 dns_evicted() ? " PEND_FULL" : "");
}

void stats_tick(void)
{
	uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

	if (now - g_t0 < 60000)
		return;
	g_t0 = now;
	stats_dump();
}
