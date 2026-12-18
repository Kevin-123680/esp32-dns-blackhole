#ifndef DNS_H
#define DNS_H

#ifdef __cplusplus
extern "C" {
#endif

void	dns_start(void);
void	dns_set_net(const char *ip, const char *mask);	/* 只收同网段客户端, mask 空/非法则关闭过滤 */
int	dns_evicted(void);		/* 读后清零: 1 = 上一分钟有 pending 表满丢包 */

#ifdef __cplusplus
}
#endif

#endif
