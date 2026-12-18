#ifndef CONFIG_H
#define CONFIG_H

/* 改这里: 填自己的 2.4G Wi-Fi 和静态 IP */
#define WIFI_SSID	"YOUR_WIFI_SSID"
#define WIFI_PASS	"YOUR_WIFI_PASSWORD"

/* 板子固定 IP，和路由器同网段 */
#define MY_IP		"192.168.1.53"
#define MY_GW		"192.168.1.1"
#define MY_MASK		"255.255.255.0"

/* 上游，按延迟挑 */
#define UP1_IP		"223.5.5.5"
#define UP2_IP		"119.29.29.29"

#define DNS_PORT	53
#define UP_TIMEOUT_MS	800		/* 上游超时, 超了回 SERVFAIL */
#define CACHE_TTL_MAX	300		/* TTL 裁剪上限, 秒 */
#define CACHE_N		128
#define PEND_N		64
#define TASK_STACK	8192		/* 收包缓冲区两个 1.5KB 在用, 留够余量 */

#endif
