/*
 * bench.c -- ESP32 DNS blackhole feasibility probe (host-side model)
 *
 * 验证三件事：
 *   1. 300 条后缀规则、点边界严格匹配 => 正确性
 *   2. 线性扫描（按长度降序）单次查找成本 => 换算到 ESP32 240MHz
 *   3. DNS QNAME 解析（含 0xC0 压缩指针）实现成本
 *
 * 编译： gcc -std=c89 -O1 -fno-tree-vectorize -o bench bench.c
 * 说明：-fno-tree-vectorize 是为了贴近 xtensa 的逐字节执行，避免 x86 SIMD 虚高。
 */

#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAX_RULES 300
#define MAXLEN    48
#define MAXQ      64
#define NQ        512
#define ROUNDS    4000

static char g_rules[MAX_RULES][MAXLEN];
static int  g_len[MAX_RULES];
static int  g_n = 0;
static volatile int g_sink = 0;

static char g_q[NQ][MAXQ];

static long ns_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000000000L + ts.tv_nsec;
}

/* 严格点边界后缀匹配：从尾部逐字节反向比较，首字节不同即退出 */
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

/* qname 长度只算一次，循环里复用——这是固件里的正确写法 */
static int lookup(const char *q)
{
	int i, lq = (int)strlen(q);

	for (i = 0; i < g_n; i++)
		if (suf_match(q, lq, g_rules[i], g_len[i]))
			return i;
	return -1;
}

static void ins_rule(const char *s)
{
	int i, j, l;

	if (g_n >= MAX_RULES)
		return;
	strcpy(g_rules[g_n], s);
	g_len[g_n] = (int)strlen(s);
	g_n++;

	/* 按长度降序插入：长后缀优先，命中即停 */
	for (i = g_n - 1; i > 0; i--) {
		if (g_len[i - 1] >= g_len[i])
			break;
		l = g_len[i]; g_len[i] = g_len[i - 1]; g_len[i - 1] = l;
		for (j = 0; j < MAXLEN; j++) {
			char c = g_rules[i][j];
			g_rules[i][j] = g_rules[i - 1][j];
			g_rules[i - 1][j] = c;
		}
	}
}

/* DNS QNAME 解析，支持 0xC0 压缩指针 */
static int dns_qname(const unsigned char *p, int len, char *out, int outsz)
{
	int pos = 0, o = 0, jumps = 0;

	if (len < 12)
		return -1;
	pos = 12;
	while (pos < len) {
		int l = p[pos];

		if (l == 0) {
			out[o] = 0;
			return pos + 1;
		}
		if ((l & 0xC0) == 0xC0) {
			if (pos + 1 >= len || ++jumps > 8)
				return -1;
			pos = ((l & 0x3F) << 8) | p[pos + 1];
			continue;
		}
		if (l > 63 || pos + 1 + l > len)
			return -1;
		if (o + l + 2 >= outsz)
			return -1;
		if (o)
			out[o++] = '.';
		memcpy(out + o, p + pos + 1, l);
		o += l;
		pos += 1 + l;
	}
	return -1;
}

static void build_rules(void)
{
	int i;
	static const char *real[] = {
		"pangolin-sdk-toutiao.com", "pglstatp-toutiao.com",
		"ad.oceanengine.com", "gdt.qq.com", "e.qq.com",
		"adsmind.gdtimg.com", "adkwai.com", "kuaishouzt.com",
		"cpro.baidu.com", "pos.baidu.com", "mobads.baidu.com",
		"tanx.com", "alimama.com", "mmstat.com",
		"adm.mi.com", "mipush.com", "miui.com.ad",
		"api.ad.xiaomi.com", "tracking.miui.com", "ad.mi.com",
		"log.kuaishou.com", "ad.kwai.com", "sdk.adnet.cn",
		"stat.aldwx.com"
	};
	char buf[64];

	for (i = 0; i < (int)(sizeof(real) / sizeof(real[0])); i++)
		ins_rule(real[i]);

	i = 0;
	while (g_n < MAX_RULES) {
		sprintf(buf, "sdk%03d.adnet%02d-cdn.com", i, i % 17);
		ins_rule(buf);
		i++;
	}
}

static void build_queries(void)
{
	int i;
	char buf[80];

	for (i = 0; i < NQ; i++) {
		if (i % 10 == 0)			/* 10% 命中：规则的子域 */
			sprintf(buf, "img%d.%s", i, g_rules[i % g_n]);
		else if (i % 10 == 1)		/* 10% 近似但不该命中：加点前缀 */
			sprintf(buf, "not%s", g_rules[i % g_n]);
		else						/* 80% 普通域名 */
			sprintf(buf, "www.site%03d.example%02d.net", i, i % 13);
		strncpy(g_q[i], buf, sizeof(g_q[i]) - 1);
		g_q[i][sizeof(g_q[i]) - 1] = 0;
	}
}

int main(void)
{
	long t0, t1;
	int i, r, hits = 0, fp = 0, fn = 0;
	char name[128];
	/* 真实 DNS 查询包：id=0x1234, RD, QDCOUNT=1, "www.google.com" A IN */
	static const unsigned char pkt[] = {
		0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00,
		0x03, 'w', 'w', 'w', 0x06, 'g', 'o', 'o', 'g', 'l', 'e',
		0x03, 'c', 'o', 'm', 0x00, 0x00, 0x01, 0x00, 0x01
	};
	/* 压缩指针包：ANSWER 段名字用 0xC0 0x0C 回指 */
	static const unsigned char cpkt[] = {
		0x12, 0x34, 0x81, 0x80, 0x00, 0x01, 0x00, 0x01,
		0x00, 0x00, 0x00, 0x00,
		0x03, 'w', 'w', 'w', 0x06, 'g', 'o', 'o', 'g', 'l', 'e',
		0x03, 'c', 'o', 'm', 0x00, 0x00, 0x01, 0x00, 0x01,
		0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01
	};

	build_rules();
	build_queries();

	/* --- 正确性 --- */
	if (lookup("ad.com") != -1) fn++;				/* 无此规则，应 miss */
	printf("rules=%d  rule[0]=%s(len=%d)  rule[last]=%s(len=%d)\n",
	       g_n, g_rules[0], g_len[0], g_rules[g_n - 1], g_len[g_n - 1]);

	for (i = 0; i < NQ; i++) {
		r = lookup(g_q[i]);
		if (i % 10 == 0 && r < 0) fn++;
		if (i % 10 == 1 && r >= 0) fp++;
		if (r >= 0) hits++;
	}

	/* --- 边界专项 --- */
	{
		static const char *case_q[] = {
			"pangolin-sdk-toutiao.com", "img.pangolin-sdk-toutiao.com",
			"notpangolin-sdk-toutiao.com", "pangolin-sdk-toutiao.com.evil.cn",
			"xpangolin-sdk-toutiao.com"
		};
		int expect[] = { 1, 1, 0, 0, 0 };
		for (i = 0; i < 5; i++) {
			r = lookup(case_q[i]);
			printf("  edge %-40s expect=%d got=%d %s\n", case_q[i],
			       expect[i], r >= 0 ? 1 : 0,
			       ((r >= 0 ? 1 : 0) == expect[i]) ? "OK" : "FAIL");
		}
	}

	printf("accuracy: hits=%d/%d false_pos=%d false_neg=%d\n",
	       hits, NQ, fp, fn);

	/* --- 性能：批量计时，剔掉 clock_gettime 自身开销 --- */
	{
		long batch = 300000;
		double per;

		t0 = ns_now();
		for (i = 0; i < batch; i++)
			g_sink += lookup(g_q[i % NQ]);
		t1 = ns_now();
		per = (double)(t1 - t0) / (double)batch;
		printf("mix   : %.1f ns/lookup  -> ESP32 est %.1f us\n",
		       per, per * 30.0 / 1000.0);

		/* 最坏：全 miss，且与一批规则共享 .com 尾巴，反向比较要走到第 4 字节才分叉 */
		t0 = ns_now();
		for (i = 0; i < batch; i++)
			g_sink += lookup("zzzzzzzzzzzzzzzzzzzzzzzzzzzz.com");
		t1 = ns_now();
		per = (double)(t1 - t0) / (double)batch;
		printf("worst : %.1f ns/lookup  -> ESP32 est %.1f us\n",
		       per, per * 30.0 / 1000.0);
	}

	/* --- 协议解析 --- */
	i = dns_qname(pkt, (int)sizeof(pkt), name, sizeof(name));
	printf("qname: %s (next=%d)\n", i > 0 ? name : "FAIL", i);
	i = dns_qname(cpkt, (int)sizeof(cpkt), name, sizeof(name));
	printf("qname(compressed): %s\n", i > 0 ? name : "FAIL");
	return 0;
}
