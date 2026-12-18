/*
 * test_rules.c -- 宿主机上验证 rules.c: DNS2 哈希块载入、CRC/升序校验、
 *                 后缀匹配、精确白名单、失败保留旧表、兜底
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rules.h"

static unsigned char g_buf[65536];
static unsigned char g_bad[65536];
static unsigned char g_syn[256];

static int load_file(unsigned char *dst, int cap, const char *path, int *len)
{
	FILE *f = fopen(path, "rb");
	int n;

	if (!f)
		return -1;
	n = (int)fread(dst, 1, (size_t)cap, f);
	fclose(f);
	*len = n;
	return 0;
}

static void chk(const char *q, int want)
{
	int got = rules_match(q) ? 1 : 0;

	printf("  %-42s want=%d got=%d %s\n", q, want, got,
	       got == want ? "OK" : "FAIL");
	if (got != want)
		exit(1);
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v & 0xFF);
	p[1] = (unsigned char)((v >> 8) & 0xFF);
}

static void put32(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v & 0xFF);
	p[1] = (unsigned char)((v >> 8) & 0xFF);
	p[2] = (unsigned char)((v >> 16) & 0xFF);
	p[3] = (unsigned char)((v >> 24) & 0xFF);
}

static void put5(unsigned char *p, uint64_t v)
{
	int i;

	for (i = 0; i < 5; i++)
		p[i] = (unsigned char)((v >> (8 * i)) & 0xFF);
}

/* 构造一个最小 DNS2 块: 两个 block, 一个 allow */
static int make_syn(void)
{
	const char *blk[2] = { "ad.test.com", "blocked.test" };
	const char *alw[1] = { "ok.ad.test.com" };
	uint64_t bh[2], ah[1], t;
	unsigned char *p = g_syn + RULE_HDR;
	int i, len;

	bh[0] = rules_hash40(blk[0]);
	bh[1] = rules_hash40(blk[1]);
	if (bh[0] > bh[1]) {
		t = bh[0]; bh[0] = bh[1]; bh[1] = t;
	}
	ah[0] = rules_hash40(alw[0]);

	memset(g_syn, 0, sizeof(g_syn));
	memcpy(g_syn, "DNS2", 4);
	put16(g_syn + 4, RULE_VER);
	put16(g_syn + 6, RULE_HDR);
	put32(g_syn + 8, 2);
	put32(g_syn + 12, 1);
	len = (2 + 1) * RULE_HASH_BYTES;
	put32(g_syn + 16, (unsigned)len);
	for (i = 0; i < 2; i++)
		put5(p + i * RULE_HASH_BYTES, bh[i]);
	put5(p + 2 * RULE_HASH_BYTES, ah[0]);
	put32(g_syn + 20, crc32(p, len));
	return RULE_HDR + len;
}

int main(int argc, char **argv)
{
	int n, r, before, slen;
	const char *bin = argc > 1 ? argv[1] : "data/rules.bin";

	if (load_file(g_buf, (int)sizeof(g_buf), bin, &n)) {
		bin = "../data/rules.bin";		/* 从 verify/ 目录跑时 */
		if (load_file(g_buf, (int)sizeof(g_buf), bin, &n)) {
			printf("open rules.bin fail\n");
			return 1;
		}
	}
	printf("blob %d bytes, hash(ad.mi.com)=%010llx\n", n,
	       (unsigned long long)rules_hash40("ad.mi.com"));
	if (rules_hash40("ad.mi.com") != 0x20e26c1a57ULL) {
		printf("FAIL: hash vector mismatch\n");
		return 1;
	}

	r = rules_load(g_buf, n);
	printf("load -> %d, count=%d allow=%d ver=%u\n", r,
	       rules_count(), rules_allow_count(), (unsigned)rules_ver());
	if (r < 100 || r != rules_count() || rules_allow_count() != 0 ||
	    rules_ver() != RULE_VER)
		return 1;

	chk("pangolin-sdk-toutiao.com", 1);
	chk("img.pangolin-sdk-toutiao.com", 1);
	chk("a.b.c.pangolin-sdk-toutiao.com", 1);
	chk("notpangolin-sdk-toutiao.com", 0);
	chk("pangolin-sdk-toutiao.com.evil.cn", 0);
	chk("www.baidu.com", 0);
	chk("AD.MI.COM", 0);		/* 大小写由 dns.c 的 lower() 处理, 这里按小写口径 */
	chk("ad.mi.com", 1);
	chk("x.ad.mi.com", 1);

	/* 坏 crc / 坏 magic / 未排序: 都拒载, 旧表指针和匹配不受影响 */
	before = rules_count();
	memcpy(g_bad, g_buf, (size_t)n);
	g_bad[RULE_HDR + 5] ^= 0xFF;
	r = rules_load(g_bad, n);
	printf("bad crc -> %d, count=%d (before=%d)\n", r, rules_count(), before);
	if (r != -1 || rules_count() != before || !rules_match("ad.mi.com"))
		return 1;

	g_bad[0] = 'X';
	g_bad[RULE_HDR + 5] ^= 0xFF;	/* 还原载荷, 只坏 magic */
	printf("bad magic -> %d\n", rules_load(g_bad, n));
	if (rules_load(g_bad, n) != -1 || rules_count() != before)
		return 1;

	memcpy(g_bad, g_buf, (size_t)n);
	put5(g_bad + RULE_HDR + RULE_HASH_BYTES, 0);	/* 第二条 < 第一条 */
	put32(g_bad + 20, crc32(g_bad + RULE_HDR, n - RULE_HDR));
	printf("unsorted -> %d\n", rules_load(g_bad, n));
	if (rules_load(g_bad, n) != -1 || rules_count() != before)
		return 1;

	/* 精确白名单: 只放行 qname 本身, 子域仍被 block 后缀拦住 */
	slen = make_syn();
	r = rules_load(g_syn, slen);
	printf("syn load -> %d, count=%d allow=%d\n", r,
	       rules_count(), rules_allow_count());
	if (r != 2 || rules_count() != 2 || rules_allow_count() != 1)
		return 1;
	chk("ad.test.com", 1);
	chk("x.ad.test.com", 1);
	chk("ok.ad.test.com", 0);
	chk("x.ok.ad.test.com", 1);
	chk("blocked.test", 1);
	chk("other.test", 0);

	rules_fallback();
	printf("fallback count=%d allow=%d ver=%u\n", rules_count(),
	       rules_allow_count(), (unsigned)rules_ver());
	if (rules_count() != 20 || rules_allow_count() != 0 || rules_ver() != 0)
		return 1;
	chk("adm.mi.com", 1);
	chk("x.ad.mi.com", 1);
	chk("www.baidu.com", 0);

	printf("ALL OK\n");
	return 0;
}