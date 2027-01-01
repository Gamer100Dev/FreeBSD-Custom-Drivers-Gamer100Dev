/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FREEBSD_DRM_HEAP_H
#define FREEBSD_DRM_HEAP_H
#include <sys/param.h>
#include <sys/malloc.h>
/* Stable across detach and the last deferred object callback. */
MALLOC_DECLARE(M_DRMHEAP);
#endif
