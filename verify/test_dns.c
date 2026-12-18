/*
 * test_dns.c -- 把 dns.c 整个吃进来, 直接测报文构造
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "dns.c"

/* --- 桩实现 --- */
uint16_t htons(uint16_t v) { return v; }
uint32_t htonl(uint32_t v) { return v; }
uint32_t inet_addr(const char *s)
{
	unsigned a, b, c, d;

	if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
		return 0xFFFFFFFFu;
	return ((uint32_t)a << 24) | ((uint32_t)b << 16) |
	       ((uint32_t)c << 8) | (uint32_t)d;
}
int socket(int d, int t, int p) { (void)d; (void)t; (void)p; return -1; }
int bind(int s, const struct sockaddr *a, socklen_t l) { (void)s; (void)a; (void)l; return -1; }
int setsockopt(int s, int l, int o, const void *v, socklen_t n) { (void)s; (void)l; (void)o; (void)v; (void)n; return 0; }
int sendto(int s, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l)
{ (void)s; (void)b; (void)f; (void)a; (void)l; return (int)n; }
int recvfrom(int s, void *b, size_t n, int f, struct sockaddr *a, socklen_t *l)
{ (void)s; (void)b; (void)n; (void)f; (void)a; (void)l; return -1; }
int select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t)
{ (void)n; (void)r; (void)w; (void)e; (void)t; return 0; }
int fcntl(int s, int c, int a) { (void)s; (void)c; (void)a; return 0; }
int close(int s) { (void)s; return 0; }
void stats_inc(int k) { (void)k; }
TickType_t xTaskGetTickCount(void) { return 0; }
int xTaskCreatePinnedToCore(void (*fn)(void *), const char *n, uint32_t st,
			    void *a, unsigned p, TaskHandle_t *h, int c)
{ (void)fn; (void)n; (void)st; (void)a; (void)p; (void)h; (void)c; return 0; }

/* ad.mi.com A 查询 */
static const uint8_t q_ad[] = {
	0xAB, 0xCD, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00,
	0x02, 'a', 'd', 0x02, 'm', 'i', 0x03, 'c', 'o', 'm', 0x00,
	0x00, 0x01, 0x00, 0x01
};

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

int main(void)
{
	uint8_t b[512];
	char name[QNAME_LEN];
	int qend, n;

	/* 1. 解析 */
	if (parse_name(q_ad, (int)sizeof(q_ad), 12, name, sizeof(name), &qend))
		return 1;
	printf("qname=%s qend=%d %s\n", name, qend,
	       (!strcmp(name, "ad.mi.com") && qend == 23) ? "OK" : "FAIL");
	if (strcmp(name, "ad.mi.com") || qend != 23)
		return 1;

	/* 2. A 黑洞应答 */
	memcpy(b, q_ad, sizeof(q_ad));
	n = build_neg(b, qend, 1);
	printf("neg A: len=%d an=%u ttl=%02x%02x%02x%02x ip=%u.%u.%u.%u %s\n",
	       n, rd16(b + 6),
	       b[qend + 4 + 6], b[qend + 4 + 7], b[qend + 4 + 8], b[qend + 4 + 9],
	       b[n - 4], b[n - 3], b[n - 2], b[n - 1],
	       (n == qend + 4 + 16 && rd16(b + 6) == 1) ? "OK" : "FAIL");
	if (n != qend + 4 + 16 || rd16(b + 6) != 1)
		return 1;
	if (b[n - 4] || b[n - 3] || b[n - 2] || b[n - 1])
		return 1;

	/* 3. AAAA 黑洞应答 */
	memcpy(b, q_ad, sizeof(q_ad));
	n = build_neg(b, qend, 28);
	printf("neg AAAA: len=%d (expect %d) %s\n", n, qend + 4 + 28,
	       n == qend + 4 + 28 ? "OK" : "FAIL");
	if (n != qend + 4 + 28)
		return 1;

	/* 4. HTTPS(65) 空应答 */
	memcpy(b, q_ad, sizeof(q_ad));
	n = build_neg(b, qend, 65);
	printf("neg HTTPS: an=%u len=%d %s\n", rd16(b + 6), n,
	       (rd16(b + 6) == 0 && n == qend + 4) ? "OK" : "FAIL");
	if (rd16(b + 6) || n != qend + 4)
		return 1;

	/* 5. 缓存应答: TTL 300 要写成 0x012C */
	memcpy(b, q_ad, sizeof(q_ad));
	n = build_a(b, qend, 0x01020304u, 300);
	printf("cache A: ttl=%02x%02x ip=%u.%u.%u.%u %s\n",
	       b[qend + 4 + 8], b[qend + 4 + 9],
	       b[n - 4], b[n - 3], b[n - 2], b[n - 1],
	       (b[qend + 4 + 8] == 0x01 && b[qend + 4 + 9] == 0x2C &&
		b[n - 4] == 1 && b[n - 1] == 4) ? "OK" : "FAIL");
	if (b[qend + 4 + 8] != 0x01 || b[qend + 4 + 9] != 0x2C)
		return 1;

	/* 6. SERVFAIL */
	memcpy(b, q_ad, sizeof(q_ad));
	n = build_fail(b, qend);
	printf("servfail: rcode=%u an=%u %s\n", b[3] & 0x0F, rd16(b + 6),
	       ((b[3] & 0x0F) == 2 && rd16(b + 6) == 0) ? "OK" : "FAIL");
	if ((b[3] & 0x0F) != 2)
		return 1;

	/* 7. 压缩指针 */
	{
		static const uint8_t cp[] = {
			0x00, 0x01, 0x81, 0x80, 0x00, 0x01, 0x00, 0x01,
			0x00, 0x00, 0x00, 0x00,
			0x03, 'w', 'w', 'w', 0x02, 'm', 'i', 0x03, 'c', 'o', 'm', 0x00,
			0x00, 0x01, 0x00, 0x01,
			0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
			0x00, 0x3C, 0x00, 0x04, 0x01, 0x02, 0x03, 0x04
		};
		if (parse_name(cp, (int)sizeof(cp), 12, name, sizeof(name), &qend))
			return 1;
		printf("compressed=%s %s\n", name, !strcmp(name, "www.mi.com") ? "OK" : "FAIL");
		if (strcmp(name, "www.mi.com"))
			return 1;
	}

	/* 8. 缓存 TTL: 上游 60s, 1s 后应剩 59s, 60s 后过期 (时间单位是 ms) */
	{
		static const uint8_t resp[] = {
			0x12, 0x34, 0x81, 0x80, 0x00, 0x01, 0x00, 0x02,
			0x00, 0x00, 0x00, 0x00,
			0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
			0x03, 'c', 'o', 'm', 0x00,
			0x00, 0x01, 0x00, 0x01,
			0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
			0x00, 0x3C, 0x00, 0x04, 0x68, 0x14, 0x17, 0x9A,
			0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
			0x00, 0x3C, 0x00, 0x04, 0xAC, 0x42, 0x93, 0xF3
		};
		uint32_t ip = 0, ttl = 0;

		take_a(resp, (int)sizeof(resp), "example.com", 1000);
		if (!cache_get("example.com", 2000, &ip, &ttl) ||
		    ip != 0x6814179AU || ttl != 59)
			return 1;
		printf("cache: hit ip=%08x ttl=%u OK\n",
		       (unsigned)ip, (unsigned)ttl);
		if (cache_get("example.com", 61001, &ip, &ttl))
			return 1;
		printf("cache: expired OK\n");
	}

	/* 9. 同网段来源过滤: 10.72.8.0/24 内放行, 其它网段拒绝 */
	dns_set_net("10.72.8.53", "255.255.255.0");
	if (!net_allowed(inet_addr("10.72.8.244")) ||
	    net_allowed(inet_addr("10.72.9.1")) ||
	    net_allowed(inet_addr("192.168.1.5")))
		return 1;
	printf("subnet filter: OK\n");
	dns_set_net("bad", "bad");
	if (!net_allowed(inet_addr("8.8.8.8")))
		return 1;
	printf("subnet filter off on bad config: OK\n");

	printf("ALL OK\n");
	return 0;
}
