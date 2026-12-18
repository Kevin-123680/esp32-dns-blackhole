/*
 * dns.c -- UDP:53 黑洞 + 转发 + A 记录缓存
 *
 * 单 task 事件循环, 全静态内存, 不 malloc。
 * 命中 -> 直接现构应答; 未命中 -> 改写 ID 转发, 回包按 ID 找回客户端。
 */

#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp32-hal-log.h"
#include "config.h"
#include "dns.h"
#include "rules.h"
#include "stats.h"

#define MAXP	1500
#define QSEC	12
#define QSAVE	96

static const uint8_t ANS_A[16] = {
	0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
	0x00, 0x00, 0x00, 0x3C, 0x00, 0x04,
	0x00, 0x00, 0x00, 0x00
};

static const uint8_t ANS_AAAA[28] = {
	0xC0, 0x0C, 0x00, 0x1C, 0x00, 0x01,
	0x00, 0x00, 0x00, 0x3C, 0x00, 0x10,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

struct pend {
	struct sockaddr_in cli;
	char	name[QNAME_LEN];
	uint8_t q[QSAVE];		/* 原包前 96 字节, 超时用来回 SERVFAIL */
	uint32_t tick;
	uint16_t cid;
	uint16_t qtype;
	uint16_t qlen;
	uint16_t qend;
	uint8_t used;
};

struct cent {
	char	name[QNAME_LEN];
	uint32_t ip;
	uint32_t exp;
	uint8_t used;
};

static int	g_sock = -1;
static int	g_up = -1;
static int	g_upidx;
static uint32_t	g_uperr;			/* 连续超时累计, 成功一次清零 */
static struct sockaddr_in g_upaddr;

static struct pend g_pend[PEND_N];
static struct cent g_cache[CACHE_N];

static volatile uint8_t g_evict;		/* 表满丢包标志, 日志用 */
static uint32_t g_net;
static uint32_t g_mask;			/* 0 = 不启用来源网段过滤 */

/* ---------------- 小工具 ---------------- */

static uint32_t now_ms(void)
{
	return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

void dns_set_net(const char *ip, const char *mask)
{
	uint32_t a = inet_addr(ip);
	uint32_t m = inet_addr(mask);

	if (a == 0xFFFFFFFFu || m == 0 || m == 0xFFFFFFFFu) {
		g_net = 0;
		g_mask = 0;
		ESP_LOGW("dns", "source subnet filter off");
		return;
	}
	g_mask = m;
	g_net = a & m;
	ESP_LOGI("dns", "source subnet filter on: %s / %s", ip, mask);
}

static int net_allowed(uint32_t addr)
{
	if (!g_mask)
		return 1;
	return (addr & g_mask) == g_net;
}


static void put_u16(uint8_t *p, int v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xFF);
}

static void lower(char *s)
{
	for (; *s; s++)
		if (*s >= 'A' && *s <= 'Z')
			*s = (char)(*s - 'A' + 'a');
}

/* 解析 QNAME, 支持 0xC0 压缩指针; out 为 NULL 时只求长度 */
static int parse_name(const uint8_t *p, int len, int off, char *out, int osz, int *end)
{
	int o = 0, jump = 0, next = -1;

	while (off >= 0 && off < len) {
		int l = p[off];

		if (l == 0) {
			if (next < 0)
				next = off + 1;
			if (out && osz > 0)
				out[o] = 0;
			if (end)
				*end = next;
			return 0;
		}
		if ((l & 0xC0) == 0xC0) {
			if (off + 1 >= len || ++jump > 8)
				return -1;
			if (next < 0)
				next = off + 2;
			off = ((l & 0x3F) << 8) | p[off + 1];
			continue;
		}
		if (l > 63 || off + 1 + l > len)
			return -1;
		if (out) {
			if (o + l + 2 >= osz)
				return -1;
			if (o)
				out[o++] = '.';
			memcpy(out + o, p + off + 1, l);
			o += l;
		}
		off += 1 + l;
	}
	return -1;
}

/* ---------------- 缓存 ---------------- */

static int cache_get(const char *name, uint32_t now, uint32_t *ip, uint32_t *ttl)
{
	int i;
	uint32_t rem;

	for (i = 0; i < CACHE_N; i++) {
		if (!g_cache[i].used)
			continue;
		rem = g_cache[i].exp - now;
		if ((int32_t)rem <= 0)
			continue;
		if (strcmp(g_cache[i].name, name))
			continue;
		*ip = g_cache[i].ip;
		*ttl = (rem + 999u) / 1000u;
		return 1;
	}
	return 0;
}

static void cache_put(const char *name, uint32_t ip, uint32_t exp)
{
	int i, slot = -1;
	uint32_t oldest = 0xFFFFFFFFu;

	/* 同名直接覆盖, 别占两格 */
	for (i = 0; i < CACHE_N; i++) {
		if (g_cache[i].used && !strcmp(g_cache[i].name, name)) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		for (i = 0; i < CACHE_N; i++) {
			if (!g_cache[i].used) {
				slot = i;
				break;
			}
			if (g_cache[i].exp < oldest) {
				oldest = g_cache[i].exp;
				slot = i;
			}
		}
	}
	if (slot < 0)
		return;
	strncpy(g_cache[slot].name, name, QNAME_LEN - 1);
	g_cache[slot].name[QNAME_LEN - 1] = 0;
	g_cache[slot].ip = ip;
	g_cache[slot].exp = exp;
	g_cache[slot].used = 1;
}

/* 从上游应答里挑第一条 A 塞缓存 */
static void take_a(const uint8_t *p, int n, const char *name, uint32_t now)
{
	int off = QSEC, qd, an, i, end;
	uint16_t type, rdlen;
	uint32_t ttl, ip;

	if ((p[3] & 0x0F) != 0)
		return;
	qd = (p[4] << 8) | p[5];
	an = (p[6] << 8) | p[7];
	for (i = 0; i < qd; i++) {
		if (parse_name(p, n, off, 0, 0, &end))
			return;
		off = end + 4;
	}
	for (i = 0; i < an; i++) {
		if (parse_name(p, n, off, 0, 0, &end))
			return;
		off = end;
		if (off + 10 > n)
			return;
		type = (uint16_t)((p[off] << 8) | p[off + 1]);
		ttl = ((uint32_t)p[off + 4] << 24) | ((uint32_t)p[off + 5] << 16) |
		      ((uint32_t)p[off + 6] << 8) | (uint32_t)p[off + 7];
		rdlen = (uint16_t)((p[off + 8] << 8) | p[off + 9]);
		off += 10;
		if (off + rdlen > n)
			return;
		if (type == 1 && rdlen == 4) {
			if (ttl > CACHE_TTL_MAX)
				ttl = CACHE_TTL_MAX;
			ip = ((uint32_t)p[off] << 24) | ((uint32_t)p[off + 1] << 16) |
			     ((uint32_t)p[off + 2] << 8) | (uint32_t)p[off + 3];
			cache_put(name, ip, now + ttl * 1000u);
			return;
		}
		off += rdlen;
	}
}

/* ---------------- 应答构造 ---------------- */

static int build_neg(uint8_t *b, int qend, int qtype)
{
	uint8_t *a = b + qend + 4;
	int n;

	b[2] = 0x81;
	b[3] = 0x80;
	put_u16(b + 8, 0);
	put_u16(b + 10, 0);

	if (qtype == 1) {
		memcpy(a, ANS_A, sizeof(ANS_A));
		n = qend + 4 + (int)sizeof(ANS_A);
		put_u16(b + 6, 1);
	} else if (qtype == 28) {
		memcpy(a, ANS_AAAA, sizeof(ANS_AAAA));
		n = qend + 4 + (int)sizeof(ANS_AAAA);
		put_u16(b + 6, 1);
	} else {
		n = qend + 4;		/* HTTPS(65) 空应答, 别给浏览器留 hint */
		put_u16(b + 6, 0);
	}
	return n;
}

static int build_a(uint8_t *b, int qend, uint32_t ip, uint32_t ttl)
{
	uint8_t *a = b + qend + 4;

	memcpy(a, ANS_A, sizeof(ANS_A));
	a[8] = (uint8_t)((ttl >> 8) & 0xFF);
	a[9] = (uint8_t)(ttl & 0xFF);
	a[12] = (uint8_t)(ip >> 24);
	a[13] = (uint8_t)(ip >> 16);
	a[14] = (uint8_t)(ip >> 8);
	a[15] = (uint8_t)ip;
	b[2] = 0x81;
	b[3] = 0x80;
	put_u16(b + 6, 1);
	put_u16(b + 8, 0);
	put_u16(b + 10, 0);
	return qend + 4 + (int)sizeof(ANS_A);
}

static int build_fail(uint8_t *b, int qend)
{
	b[2] = 0x81;
	b[3] = 0x82;			/* RA + RCODE=SERVFAIL */
	put_u16(b + 6, 0);
	put_u16(b + 8, 0);
	put_u16(b + 10, 0);
	return qend + 4;
}

/* ---------------- 转发 ---------------- */

static void up_set(int idx)
{
	g_upidx = idx & 1;
	memset(&g_upaddr, 0, sizeof(g_upaddr));
	g_upaddr.sin_family = AF_INET;
	g_upaddr.sin_port = htons(DNS_PORT);
	g_upaddr.sin_addr.s_addr = inet_addr(g_upidx ? UP2_IP : UP1_IP);
	ESP_LOGI("dns", "upstream -> %s", g_upidx ? UP2_IP : UP1_IP);
}

/* 切换时把在途查询全部回 SERVFAIL: 旧上游的回包以后会被来源校验丢掉,
 * 留着只会超时再触发一次切换, 来回跳 */
static void flush_pend(void)
{
	uint8_t b[QSAVE];
	struct pend *p;
	int i, n;

	for (i = 0; i < PEND_N; i++) {
		p = &g_pend[i];
		if (!p->used)
			continue;
		if (p->qlen) {
			memcpy(b, p->q, p->qlen);
			n = build_fail(b, p->qend);
			sendto(g_sock, b, n, 0, (struct sockaddr *)&p->cli, sizeof(p->cli));
		}
		p->used = 0;
	}
}

static void up_switch(void)
{
	flush_pend();
	up_set(g_upidx ^ 1);
}

static void fwd(uint8_t *b, int n, int qend, const struct sockaddr_in *cli,
		const char *name, int qtype, uint32_t now)
{
	struct pend *p;
	int i, uid = -1;

	for (i = 0; i < PEND_N; i++) {
		if (!g_pend[i].used) {
			uid = i;
			break;
		}
	}
	if (uid < 0) {			/* 表满: 上游堵了, 放弃 */
		g_evict = 1;
		stats_inc(ST_ERR);
		return;
	}
	p = &g_pend[uid];
	p->cli = *cli;
	p->cid = (uint16_t)((b[0] << 8) | b[1]);
	p->qtype = (uint16_t)qtype;
	p->tick = now;
	p->used = 1;
	strncpy(p->name, name, QNAME_LEN - 1);
	p->name[QNAME_LEN - 1] = 0;
	if (n <= QSAVE) {		/* 超长包就不留了, 超时直接丢 */
		p->qlen = (uint16_t)n;
		memcpy(p->q, b, p->qlen);
		p->qend = (uint16_t)qend;
	} else {
		p->qlen = 0;
	}

	b[0] = (uint8_t)(uid >> 8);
	b[1] = (uint8_t)(uid & 0xFF);
	sendto(g_up, b, n, 0, (struct sockaddr *)&g_upaddr, sizeof(g_upaddr));
	stats_inc(ST_FWD);
}

/* ---------------- 收包 ---------------- */

static void on_client(uint32_t now)
{
	uint8_t b[MAXP];
	struct sockaddr_in cli;
	socklen_t cl;
	int n, qend, qtype, budget = 64;
	char name[QNAME_LEN];
	uint32_t ip, ttl;

	/* 一次最多处理 64 包就回主循环, 不然局域网洪泛会把上游回包饿死 */
	while (budget-- > 0) {
		cl = sizeof(cli);
		n = recvfrom(g_sock, b, sizeof(b), 0, (struct sockaddr *)&cli, &cl);
		if (n <= 0)
			return;
		/* 只服务同网段客户端, 避免被其它网段当开放解析器刷 */
		if (!net_allowed(cli.sin_addr.s_addr))
			continue;
		if (n < QSEC + 5 || (b[2] & 0x80))
			continue;
		if (parse_name(b, n, QSEC, name, sizeof(name), &qend))
			continue;
		lower(name);
		if (qend + 4 > n)
			continue;
		/* 构造应答要写到 b[qend+4 .. qend+4+28], 超出缓冲就丢.
		 * 正常查询远小于此, 只有畸形大包会撞到, 不检查就是栈溢出. */
		if (qend + 4 + (int)sizeof(ANS_AAAA) > (int)sizeof(b))
			continue;
		qtype = (b[qend] << 8) | b[qend + 1];
		stats_inc(ST_TOTAL);

		/* 命中就拦, 不分类型: MX/TXT 也别放给上游 */
		if (rules_match(name)) {
			n = build_neg(b, qend, qtype);
			sendto(g_sock, b, n, 0, (struct sockaddr *)&cli, cl);
			stats_inc(ST_BLOCK);
			continue;
		}
		if (qtype == 1 && cache_get(name, now, &ip, &ttl)) {
			n = build_a(b, qend, ip, ttl);
			sendto(g_sock, b, n, 0, (struct sockaddr *)&cli, cl);
			stats_inc(ST_CACHE);
			continue;
		}
		fwd(b, n, qend, &cli, name, qtype, now);
	}
}

static void on_up(uint32_t now)
{
	uint8_t b[MAXP];
	struct sockaddr_in from;
	socklen_t fl;
	struct pend *p;
	int n, uid;

	for (;;) {
		fl = sizeof(from);
		n = recvfrom(g_up, b, sizeof(b), 0, (struct sockaddr *)&from, &fl);
		if (n <= 0)
			return;
		if (n < QSEC)
			continue;
		/* 只认当前上游的回包, 伪造包直接丢 */
		if (from.sin_addr.s_addr != g_upaddr.sin_addr.s_addr ||
		    from.sin_port != g_upaddr.sin_port)
			continue;
		uid = (b[0] << 8) | b[1];
		if (uid >= PEND_N || !g_pend[uid].used)
			continue;
		p = &g_pend[uid];
		if (p->qtype == 1 && (b[3] & 0x0F) == 0)
			take_a(b, n, p->name, now);
		b[0] = (uint8_t)(p->cid >> 8);
		b[1] = (uint8_t)(p->cid & 0xFF);
		sendto(g_sock, b, n, 0, (struct sockaddr *)&p->cli, sizeof(p->cli));
		p->used = 0;
		g_uperr = 0;
	}
}

/* 超时: 回 SERVFAIL, 别让客户端干等 */
static void expire(uint32_t now)
{
	uint8_t b[QSAVE];			/* 只回存下的 <=96 字节包, 不用 1500 */
	struct pend *p;
	int i, n, dead = 0;

	for (i = 0; i < PEND_N; i++) {
		p = &g_pend[i];
		if (!p->used || now - p->tick < UP_TIMEOUT_MS)
			continue;

		if (p->qlen) {
			memcpy(b, p->q, p->qlen);
			n = build_fail(b, p->qend);
			sendto(g_sock, b, n, 0, (struct sockaddr *)&p->cli, sizeof(p->cli));
		}
		p->used = 0;
		dead++;
		stats_inc(ST_ERR);
	}

	/* 连续累计, 够 3 次切一次; 切完清零, 别在一轮里来回跳 */
	if (dead) {
		g_uperr += (uint32_t)dead;
		if (g_uperr >= 3) {
			ESP_LOGW("dns", "upstream timeout x%u, switch", (unsigned)g_uperr);
			g_uperr = 0;
			up_switch();
		}
	}
}

/* ---------------- 主循环 ---------------- */

static void dns_task(void *arg)
{
	fd_set rs;
	struct timeval tv;
	uint32_t now;
	int maxfd, r;

	(void)arg;
	for (;;) {
		now = now_ms();
		FD_ZERO(&rs);
		FD_SET(g_sock, &rs);
		FD_SET(g_up, &rs);
		maxfd = g_sock > g_up ? g_sock : g_up;
		tv.tv_sec = 0;
		tv.tv_usec = 100000;

		r = select(maxfd + 1, &rs, 0, 0, &tv);
		if (r > 0) {
			if (FD_ISSET(g_sock, &rs))
				on_client(now);
			if (FD_ISSET(g_up, &rs))
				on_up(now);
		}
		expire(now);
	}
}

int dns_evicted(void)
{
	int r = g_evict;

	g_evict = 0;
	return r;
}

void dns_start(void)
{
	struct sockaddr_in a;
	int fl = 1;

	g_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (g_sock < 0) {
		ESP_LOGE("dns", "socket: %d", errno);
		return;
	}
	setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, &fl, sizeof(fl));
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(DNS_PORT);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(g_sock, (struct sockaddr *)&a, sizeof(a)) < 0) {
		ESP_LOGE("dns", "bind: %d", errno);
		close(g_sock);
		g_sock = -1;
		return;
	}
	fcntl(g_sock, F_SETFL, O_NONBLOCK);

	g_up = socket(AF_INET, SOCK_DGRAM, 0);
	if (g_up < 0) {
		ESP_LOGE("dns", "up socket: %d", errno);
		close(g_sock);
		g_sock = -1;
		return;
	}
	fcntl(g_up, F_SETFL, O_NONBLOCK);
	up_set(0);

	if (xTaskCreatePinnedToCore(dns_task, "dns", TASK_STACK, 0, 6, 0, 1) != pdPASS) {
		ESP_LOGE("dns", "task create fail");
		close(g_sock);
		close(g_up);
		g_sock = g_up = -1;
		return;
	}
	ESP_LOGI("dns", "listen :53, rules=%d", rules_count());
}
