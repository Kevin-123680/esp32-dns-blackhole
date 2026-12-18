#ifndef LWIP_SOCKETS_STUB_H
#define LWIP_SOCKETS_STUB_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef unsigned int socklen_t;

struct in_addr {
	uint32_t s_addr;
};

struct sockaddr {
	uint16_t sa_family;
	char sa_data[14];
};

struct sockaddr_in {
	uint16_t sin_family;
	uint16_t sin_port;
	struct in_addr sin_addr;
	char sin_zero[8];
};

struct timeval {
	long tv_sec;
	long tv_usec;
};

typedef struct {
	unsigned long fds[16];
} fd_set;

#define AF_INET		2
#define SOCK_DGRAM	2
#define SOL_SOCKET	1
#define SO_REUSEADDR	4
#define INADDR_ANY	0u

#define FD_ZERO(s)	memset((s), 0, sizeof(*(s)))
#define FD_SET(f, s)	((s)->fds[(f) / 32] |= 1UL << ((f) % 32))
#define FD_ISSET(f, s)	((s)->fds[(f) / 32] & (1UL << ((f) % 32)))

/* POSIX 位, 真机由 lwip 的 <fcntl.h>/<errno.h> 提供 */
#define F_SETFL		4
#define O_NONBLOCK	0x80

int fcntl(int s, int cmd, int arg);
int close(int s);

uint16_t htons(uint16_t v);
uint32_t htonl(uint32_t v);
uint32_t inet_addr(const char *s);

int socket(int d, int t, int p);
int bind(int s, const struct sockaddr *a, socklen_t l);
int setsockopt(int s, int lvl, int opt, const void *v, socklen_t l);
int sendto(int s, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l);
int recvfrom(int s, void *b, size_t n, int f, struct sockaddr *a, socklen_t *l);
int select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t);

#endif
