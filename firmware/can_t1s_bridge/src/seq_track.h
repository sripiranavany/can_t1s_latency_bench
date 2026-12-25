#ifndef SEQ_TRACK_H
#define SEQ_TRACK_H

#include <stdbool.h>
#include <stdint.h>

/* Finds gaps in a counter that wraps at mask (0xff for AVTP, 0xffffffff here). */
struct seq_track {
	uint32_t next;
	bool synced;    /* false: take the first value as the starting point */
	uint32_t lost;  /* values skipped */
	uint32_t order; /* repeated or late values */
};

static inline void seq_track_update(struct seq_track *t, uint32_t val, uint32_t mask)
{
	uint32_t diff = (val - t->next) & mask;

	if (!t->synced) {
		t->synced = true;
	} else if (diff > mask / 2) {
		t->order++;
		return;
	} else {
		t->lost += diff;
	}
	t->next = (val + 1) & mask;
}

#endif /* SEQ_TRACK_H */
