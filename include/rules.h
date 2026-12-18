#ifndef RULES_H
#define RULES_H

#include <stdint.h>

/* main.cpp 是 C++, 这里的实现在 .c 里; 没有这段就链接不到 */
#ifdef __cplusplus
extern "C" {
#endif

#define QNAME_LEN	64
#define RULE_HASH_BYTES	5			/* 40-bit FNV-1a, 小端 */
#define RULE_HDR	32

/* 二进制块头:
 *   "DNS2" | ver:u16 | hdr_size:u16 | block_cnt:u32 | allow_cnt:u32
 *   | data_size:u32 | crc32:u32 | reserved[8]
 * 载荷: block_cnt 个 5 字节哈希升序, 再 allow_cnt 个 5 字节哈希升序.
 * allow 只做整域名精确匹配, 用于单域名放行, 不影响其它子域.
 */
#define RULE_MAGIC0	'D'
#define RULE_MAGIC1	'N'
#define RULE_MAGIC2	'S'
#define RULE_MAGIC3	'2'
#define RULE_VER	2
#define RULE_HDR_SIZE	32

/* Flash 里 raw 分区 "rules" 的大小; 装机容量由 mkrule.py 校验 */
#define RULE_PART_SIZE	0x250000
#define RULE_MAX_HASH	((RULE_PART_SIZE - RULE_HDR) / RULE_HASH_BYTES)

/* rules_load 只登记指针, 不复制数据; 传进来的内存需要一直有效(Flash mmap) */
int	rules_load(const uint8_t *buf, int len);
void	rules_fallback(void);
int	rules_match(const char *qname);
int	rules_count(void);
uint32_t rules_ver(void);
int	rules_allow_count(void);
uint64_t rules_hash40(const char *domain);
uint32_t crc32(const uint8_t *p, int n);
void	rules_dump(void);

#ifdef __cplusplus
}
#endif

#endif