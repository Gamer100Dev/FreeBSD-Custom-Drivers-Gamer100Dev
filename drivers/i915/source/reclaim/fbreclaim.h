/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _FBRECLAIM_H_
#define _FBRECLAIM_H_
#include <sys/param.h>

struct malloc_type;
void fb_read_enter(void);
void fb_read_exit(void);
bool fb_read_held(void);
void fb_grace_wait(void);
void fb_grace_drain(void);
struct rcu_head;
typedef void (*fb_done_t)(struct rcu_head *);
void fb_retire(struct rcu_head *, fb_done_t);
#endif
