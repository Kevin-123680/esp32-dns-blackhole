/*
 * rules.c -- 40-bit FNV-1a 哈希规则表, 指向 Flash mmap 不占 DRAM
 *
 * 规则块由 tools/mkrule.py 生成并烧进 raw 分区 "rules", main.cpp 用
 * esp_partition_mmap 映射后调 rules_load. rules.c 本身不依赖 ESP-IDF,
 * 宿主机测试直接传内存指针即可.
 *
 * 匹配: 先查 allow 区(整域名精确放行), 再从 qname 起逐个父后缀查 block 区.
 */

#include <string.h>
#include "esp32-hal-log.h"
#include "rules.h"

#define MODE_NONE	0
#define MODE_HASH	1
#define MODE_FALLBACK	2

static const uint8_t *g_block;		/* 指向升序 block 哈希数组 */
static const uint8_t *g_allow;		/* 指向升序 allow 哈希数组 */
static uint32_t	g_n;
static uint32_t	g_allow_n;
static uint32_t	g_ver;
static int	g_mode;

static const char *const g_builtin[] = {
	"pangolin-sdk-toutiao.com",	/* 穿山甲 */
	"pglstatp-toutiao.com",
	"ad.oceanengine.com",
	"gdt.qq.com",			/* 优量汇 */
	"adsmind.gdtimg.com",
	"adkwai.com",			/* 快手 */
	"kuaishouzt.com",
	"cpro.baidu.com",		/* 百青藤 */
	"pos.baidu.com",
	"mobads.baidu.com",
	"tanx.com",			/* 阿里妈妈 */
	"alimama.com",
	"mmstat.com",
	"adm.mi.com",			/* 小米 */
	"tracking.miui.com",
	"api.ad.xiaomi.com",
	"ad.mi.com",
	"log.kuaishou.com",
	"ad.kwai.com",
	"stat.aldwx.com"
};

/* ---------------- crc32 ---------------- */

static uint32_t g_crc[256];
static int g_crc_ok;

static void crc_init(void)
{
	uint32_t c;
	int i, k;

	for (i = 0; i < 256; i++) {
		c = (uint32_t)i;
		for (k = 0; k < 8; k++)
			c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
		g_crc[i] = c;
	}
	g_crc_ok = 1;
}

uint32_t crc32(const uint8_t *p, int n)
{
	uint32_t c = 0xFFFFFFFFu;
	int i;

	if (!g_crc_ok)
		crc_init();
	for (i = 0; i < n; i++)
		c = g_crc[(c ^ p[i]) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

/* ---------------- 哈希与查找 ---------------- */

/* 40-bit FNV-1a; 输入须已小写. mkrule.py 里是同一份算法, 两边必须一致 */
uint64_t rules_hash40(const char *domain)
{
	uint64_t h = 14695981039346656037ULL;
	const unsigned char *p = (const unsigned char *)domain;

	while (*p) {
		h ^= (uint64_t)*p++;
		h *= 1099511628211ULL;
	}
	return h & 0xFFFFFFFFFFULL;
}

static uint64_t get40(const uint8_t *p)
{
	return (uint64_t)p[0] | ((uint64_t)p[1] << 8) |
	       ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
	       ((uint64_t)p[4] << 32);
}

static int find_hash(const uint8_t *base, uint32_t n, uint64_t h)
{
	uint32_t lo = 0, hi = n;
	uint32_t mid;
	uint64_t v;

	while (lo < hi) {
		mid = lo + (hi - lo) / 2;
		v = get40(base + (size_t)mid * RULE_HASH_BYTES);
		if (v == h)
			return 1;
		if (v < h)
			lo = mid + 1;
		else
			hi = mid;
	}
	return 0;
}

/* ---------------- 载入 ---------------- */

static uint16_t hdr_u16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t hdr_u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* 校验升序且无重复, 避免坏块把二分查找带偏 */
static int chk_sorted(const uint8_t *base, uint32_t n)
{
	uint32_t i;
	uint64_t prev = 0, cur;

	for (i = 0; i < n; i++) {
		cur = get40(base + (size_t)i * RULE_HASH_BYTES);
		if (i && cur <= prev)
			return -1;
		prev = cur;
	}
	return 0;
}

int rules_load(const uint8_t *buf, int len)
{
	uint16_t ver, hs;
	uint32_t bn, an, ds, crc, total;
	const uint8_t *blk, *alw;

	if (!buf || len < RULE_HDR)
		return -1;
	if (buf[0] != RULE_MAGIC0 || buf[1] != RULE_MAGIC1 ||
	    buf[2] != RULE_MAGIC2 || buf[3] != RULE_MAGIC3)
		return -1;

	ver = hdr_u16(buf + 4);
	hs = hdr_u16(buf + 6);
	bn = hdr_u32(buf + 8);
	an = hdr_u32(buf + 12);
	ds = hdr_u32(buf + 16);
	crc = hdr_u32(buf + 20);
	if (ver != RULE_VER || hs != RULE_HDR_SIZE || bn < 1)
		return -1;
	if (an > RULE_MAX_HASH || bn > RULE_MAX_HASH - an)
		return -1;
	total = bn + an;
	if ((uint64_t)total * RULE_HASH_BYTES != (uint64_t)ds)
		return -1;
	if (ds > (uint32_t)(len - RULE_HDR))
		return -1;
	if (crc32(buf + RULE_HDR, (int)ds) != crc)
		return -1;

	blk = buf + RULE_HDR;
	alw = blk + (size_t)bn * RULE_HASH_BYTES;
	if (chk_sorted(blk, bn) || chk_sorted(alw, an))
		return -1;

	/* 全部校验通过才切换, 失败时旧表完好 */
	g_block = blk;
	g_allow = alw;
	g_n = bn;
	g_allow_n = an;
	g_ver = ver;
	g_mode = MODE_HASH;
	ESP_LOGI("rules", "load ok: %u block, %u allow, ver=%u",
		 (unsigned)bn, (unsigned)an, (unsigned)ver);
	return (int)bn;
}

void rules_fallback(void)
{
	g_block = 0;
	g_allow = 0;
	g_n = (uint32_t)(sizeof(g_builtin) / sizeof(g_builtin[0]));
	g_allow_n = 0;
	g_ver = 0;
	g_mode = MODE_FALLBACK;
	ESP_LOGW("rules", "fallback: %u rules", (unsigned)g_n);
}

/* ---------------- 匹配 ---------------- */

static int suf_match(const char *q, int lq, const char *r, int lr)
{
	int i;

	if (lr > lq)
		return 0;
	for (i = 1; i <= lr; i++)
		if (q[lq - i] != r[lr - i])
			return 0;
	if (lr == lq)
		return 1;
	return q[lq - lr - 1] == '.';
}

static int fallback_match(const char *qname)
{
	uint32_t i;
	int lq = (int)strlen(qname);

	for (i = 0; i < g_n; i++)
		if (suf_match(qname, lq, g_builtin[i],
			      (int)strlen(g_builtin[i])))
			return 1;
	return 0;
}

int rules_match(const char *qname)
{
	const char *p;

	if (g_mode == MODE_FALLBACK)
		return fallback_match(qname);
	if (g_mode != MODE_HASH)
		return 0;

	/* 白名单只精确匹配整域名; 子域仍走 block 后缀匹配 */
	if (find_hash(g_allow, g_allow_n, rules_hash40(qname)))
		return 0;

	for (p = qname; *p; ) {
		if (find_hash(g_block, g_n, rules_hash40(p)))
			return 1;
		p = strchr(p, '.');
		if (!p)
			break;
		p++;
	}
	return 0;
}

int rules_count(void)
{
	return (int)g_n;
}

int rules_allow_count(void)
{
	return (int)g_allow_n;
}

uint32_t rules_ver(void)
{
	return g_ver;
}

void rules_dump(void)
{
	uint32_t i;

	if (g_mode != MODE_FALLBACK) {
		ESP_LOGI("rules", "hash mode: block=%u allow=%u ver=%u",
			 (unsigned)g_n, (unsigned)g_allow_n,
			 (unsigned)g_ver);
		return;
	}
	for (i = 0; i < g_n; i++)
		ESP_LOGI("rules", "%u %s", (unsigned)i, g_builtin[i]);
}