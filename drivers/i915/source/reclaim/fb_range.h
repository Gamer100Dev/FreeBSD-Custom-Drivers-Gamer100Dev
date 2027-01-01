/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FB_RANGE_H
#define FB_RANGE_H
#include <sys/types.h>
#include <sys/queue.h>
struct fb_claim {
	TAILQ_ENTRY(fb_claim) link;
	uint64_t start, last;
	device_t owner;
	bool *released;
};
int fb_claim_insert(struct fb_claim *, uint64_t, uint64_t, device_t);
void fb_claim_release(struct fb_claim *);
int fb_evict_range(uint64_t, uint64_t);
#endif
