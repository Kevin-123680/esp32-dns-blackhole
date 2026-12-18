#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_partition.h>
#include <esp_spi_flash.h>

#include "config.h"
#include "dns.h"
#include "rules.h"
#include "stats.h"

/* NVS 命名空间; config.h 只是出厂默认值, 串口改过的配置存这里 */
static char g_ssid[33];
static char g_pass[65];
static char g_ip[16];
static char g_gw[16];
static char g_mask[16];

static spi_flash_mmap_handle_t g_rules_map;
static char g_cmd[160];
static int g_cmd_n;

/* 重启原因, 上电第一行打出来, 掉压重启一眼能看见 */
static const char *reset_name(int r)
{
	switch (r) {
	case ESP_RST_POWERON:	return "POWERON";
	case ESP_RST_SW:	return "SW";
	case ESP_RST_PANIC:	return "PANIC";
	case ESP_RST_BROWNOUT:	return "BROWNOUT";
	case ESP_RST_INT_WDT:
	case ESP_RST_TASK_WDT:
	case ESP_RST_WDT:	return "WDT";
	case ESP_RST_DEEPSLEEP:	return "DEEPSLEEP";
	default:		return "OTHER";
	}
}

static void copy_str(char *dst, size_t cap, const char *src)
{
	size_t n = strlen(src);

	if (n >= cap)
		n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = 0;
}

/* ---------------- 配置: NVS + 默认值 ---------------- */

static int valid_ip(const char *s)
{
	IPAddress a;

	return a.fromString(s) ? 1 : 0;
}

static int net_valid(const char *ip, const char *gw, const char *mask)
{
	IPAddress a, g, m;
	uint32_t ua, ug, um;

	if (!a.fromString(ip) || !g.fromString(gw) || !m.fromString(mask))
		return 0;
	ua = (uint32_t)a;
	ug = (uint32_t)g;
	um = (uint32_t)m;
	if (!um || ua == ug)
		return 0;
	return (ua & um) == (ug & um);
}

static void cfg_wifi_defaults(void)
{
	copy_str(g_ssid, sizeof(g_ssid), WIFI_SSID);
	copy_str(g_pass, sizeof(g_pass), WIFI_PASS);
}

static void cfg_net_defaults(void)
{
	copy_str(g_ip, sizeof(g_ip), MY_IP);
	copy_str(g_gw, sizeof(g_gw), MY_GW);
	copy_str(g_mask, sizeof(g_mask), MY_MASK);
}

static void cfg_load(void)
{
	Preferences p;
	String s;

	cfg_wifi_defaults();
	cfg_net_defaults();
	if (!p.begin("dnsbh", false))
		return;

	if (p.isKey("ssid")) {
		s = p.getString("ssid", "");
		if (s.length() >= 1 && s.length() < sizeof(g_ssid))
			copy_str(g_ssid, sizeof(g_ssid), s.c_str());
	}
	if (p.isKey("pass")) {
		s = p.getString("pass", "");
		if (s.length() < sizeof(g_pass))
			copy_str(g_pass, sizeof(g_pass), s.c_str());
	}
	if (p.isKey("ip")) {
		s = p.getString("ip", "");
		if (s.length() < sizeof(g_ip) && valid_ip(s.c_str()))
			copy_str(g_ip, sizeof(g_ip), s.c_str());
	}
	if (p.isKey("gw")) {
		s = p.getString("gw", "");
		if (s.length() < sizeof(g_gw) && valid_ip(s.c_str()))
			copy_str(g_gw, sizeof(g_gw), s.c_str());
	}
	if (p.isKey("mask")) {
		s = p.getString("mask", "");
		if (s.length() < sizeof(g_mask) && valid_ip(s.c_str()))
			copy_str(g_mask, sizeof(g_mask), s.c_str());
	}
	p.end();
	if (!net_valid(g_ip, g_gw, g_mask))
		cfg_net_defaults();
}

static int cfg_save_wifi(const char *ssid, const char *pass)
{
	Preferences p;

	if (!p.begin("dnsbh", false))
		return 0;
	p.putString("ssid", ssid);
	p.putString("pass", pass);
	p.end();
	return 1;
}

static int cfg_save_net(const char *ip, const char *gw, const char *mask)
{
	Preferences p;

	if (!p.begin("dnsbh", false))
		return 0;
	p.putString("ip", ip);
	p.putString("gw", gw);
	p.putString("mask", mask);
	p.end();
	return 1;
}

static void cfg_dump(void)
{
	Serial.printf("[cfg] ssid=%s pass=%s ip=%s gw=%s mask=%s\n",
		      g_ssid, g_pass[0] ? "***" : "(empty)",
		      g_ip, g_gw, g_mask);
}

static void cfg_restart(void)
{
	Serial.println("[cfg] saved, restarting");
	delay(200);
	ESP.restart();
}

static void cmd_wifi(char *arg)
{
	char *sp;
	size_t l1, l2;

	sp = strchr(arg, ' ');
	if (!sp) {
		Serial.println("[cfg] usage: wifi <ssid> <pass>");
		return;
	}
	*sp++ = 0;
	l1 = strlen(arg);
	l2 = strlen(sp);
	if (l1 < 1 || l1 > 32 || l2 > 64) {
		Serial.println("[cfg] bad ssid/pass length");
		return;
	}
	if (!cfg_save_wifi(arg, sp)) {
		Serial.println("[cfg] nvs save fail");
		return;
	}
	cfg_restart();
}

static void cmd_net(char *arg)
{
	char ip[16], gw[16], mask[16];

	if (sscanf(arg, "%15s %15s %15s", ip, gw, mask) != 3 ||
	    !net_valid(ip, gw, mask)) {
		Serial.println("[cfg] usage: net <ip> <gw> <mask> (same subnet, ip!=gw)");
		return;
	}
	if (!cfg_save_net(ip, gw, mask)) {
		Serial.println("[cfg] nvs save fail");
		return;
	}
	cfg_restart();
}

static void cmd_reset(void)
{
	Preferences p;

	if (p.begin("dnsbh", false)) {
		p.clear();
		p.end();
	}
	Serial.println("[cfg] cleared, restarting");
	delay(200);
	ESP.restart();
}

static void cmd_run(char *line)
{
	if (!strncmp(line, "wifi ", 5))
		cmd_wifi(line + 5);
	else if (!strncmp(line, "net ", 4))
		cmd_net(line + 4);
	else if (!strcmp(line, "resetcfg"))
		cmd_reset();
	else
		Serial.println("[cfg] usage: wifi <ssid> <pass> | net <ip> <gw> <mask> | resetcfg");
}

/* ---------------- 规则: raw 分区 mmap ---------------- */

static void load_rules(void)
{
	const esp_partition_t *part;
	const void *ptr = 0;
	int r;

	part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
					ESP_PARTITION_SUBTYPE_ANY, "rules");
	if (!part) {
		Serial.println("[main] no rules partition, fallback");
		rules_fallback();
		return;
	}
	if (esp_partition_mmap(part, 0, part->size, SPI_FLASH_MMAP_DATA,
			       &ptr, &g_rules_map) != ESP_OK) {
		Serial.println("[main] rules mmap fail, fallback");
		rules_fallback();
		return;
	}
	r = rules_load((const uint8_t *)ptr, (int)part->size);
	if (r < 0) {
		Serial.println("[main] rules partition bad, fallback");
		rules_fallback();
	}
}

/* 只发起连接, 不阻塞; 连上/断线由 wifi_tick 处理, 路由器后起来也能自愈 */
static void wifi_begin(void)
{
	IPAddress ip, gw, mask;

	WiFi.persistent(false);
	WiFi.mode(WIFI_STA);
	WiFi.setSleep(false);			/* 必须关, 否则延迟抖到几百 ms */

	if (!ip.fromString(g_ip) || !gw.fromString(g_gw) ||
	    !mask.fromString(g_mask)) {
		cfg_net_defaults();
		ip.fromString(g_ip);
		gw.fromString(g_gw);
		mask.fromString(g_mask);
	}
	WiFi.config(ip, gw, mask);

	WiFi.begin(g_ssid, g_pass);
	Serial.printf("[wifi] join %s\n", g_ssid);
}

/* 每秒调一次: 状态变化打日志, 断开每 10 秒重试一次 */
static void wifi_tick(void)
{
	static uint8_t up;
	static uint32_t last_try;
	uint32_t now = millis();

	if (WiFi.status() == WL_CONNECTED) {
		if (!up) {
			up = 1;
			Serial.printf("[wifi] up, ip=%s rssi=%d\n",
				      WiFi.localIP().toString().c_str(), WiFi.RSSI());
		}
		return;
	}
	if (up) {
		up = 0;
		Serial.println("[wifi] lost, reconnecting");
	}
	if (now - last_try < 10000)
		return;
	last_try = now;
	WiFi.reconnect();
}

void setup()
{
	Serial.begin(115200);
	delay(200);
	Serial.println("\n=== esp32 dns blackhole ===");
	Serial.printf("[main] reset=%s\n", reset_name((int)esp_reset_reason()));

	cfg_load();
	cfg_dump();

	load_rules();
	Serial.printf("[rules] %d rules, allow=%d, ver=%u\n",
		      rules_count(), rules_allow_count(),
		      (unsigned)rules_ver());

	wifi_begin();
	dns_set_net(g_ip, g_mask);
	dns_start();				/* bind 53 不依赖网络, 先起服务 */
}

/* 串口: d=规则摘要 s=统计 c=配置; 行命令 wifi/net 写 NVS 后重启 */
void loop()
{
	int c;

	stats_tick();
	wifi_tick();
	while ((c = Serial.read()) >= 0) {
		if (g_cmd_n > 0) {
			if (c == '\r')
				continue;
			if (c == '\n') {
				g_cmd[g_cmd_n] = 0;
				cmd_run(g_cmd);
				g_cmd_n = 0;
				continue;
			}
			if (g_cmd_n < (int)sizeof(g_cmd) - 1)
				g_cmd[g_cmd_n++] = (char)c;
			continue;
		}
		if (c == 'd')
			rules_dump();
		else if (c == 's')
			stats_dump();
		else if (c == 'c')
			cfg_dump();
		else if (c == 'w' || c == 'n' || c == 'r')
			g_cmd[g_cmd_n++] = (char)c;
	}
	delay(100);				/* 100ms 够喂狗, 串口响应也跟手 */
}