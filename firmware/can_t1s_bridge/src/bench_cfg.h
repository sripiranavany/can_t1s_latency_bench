#ifndef BENCH_CFG_H
#define BENCH_CFG_H

#include <stdbool.h>
#include <stdint.h>

enum bench_role {
	BENCH_ROLE_AUTONOMOUS,  /* forwards frames only, no generation or recording */
	BENCH_ROLE_MEASUREMENT, /* generates test frames and records timestamps/stats */
};

enum bench_dir {
	BENCH_DIR_CAN2ETH,
	BENCH_DIR_ETH2CAN,
	BENCH_DIR_BOTH,
};

enum bench_output {
	BENCH_OUT_NONE,    /* record nothing */
	BENCH_OUT_SUMMARY, /* min/avg/max/stddev, loss, after the run */
	BENCH_OUT_CSV,     /* one line per frame, dumped after the run */
	BENCH_OUT_RAW,     /* raw timestamps per frame, dumped after the run */
};

struct bench_cfg {
	enum bench_role role;
	enum bench_dir dir;
	enum bench_output output;
	uint32_t count;     /* frames to send; 0 = run until stopped */
	uint32_t period_us; /* gap between frames (generator) */
	uint8_t size;       /* CAN payload bytes, 0..8 (classic CAN) */
	uint32_t can_id;    /* CAN ID of generated frames */
	bool ext_id;        /* 29-bit ID instead of 11-bit */
	bool marker;        /* toggle marker GPIOs for logic-analyzer timing */
	uint32_t warmup;    /* leading frames excluded from statistics */
};

const struct bench_cfg *bench_cfg_get(void);
void bench_cfg_set(const struct bench_cfg *new_cfg);

#endif /* BENCH_CFG_H */
