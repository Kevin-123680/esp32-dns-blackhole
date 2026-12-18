#ifndef STATS_H
#define STATS_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
	ST_TOTAL = 0,
	ST_BLOCK,
	ST_CACHE,
	ST_FWD,
	ST_ERR,
	ST_MAX
};

void stats_inc(int k);
void stats_tick(void);
void stats_dump(void);

#ifdef __cplusplus
}
#endif

#endif
