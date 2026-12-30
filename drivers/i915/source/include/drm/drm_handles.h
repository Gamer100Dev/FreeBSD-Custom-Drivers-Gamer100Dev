/* SPDX-License-Identifier: MIT */
#ifndef DRM_HANDLES_H
#define DRM_HANDLES_H
#ifdef __FreeBSD__
#include <sys/param.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/tree.h>
#include <linux/idr.h>
struct drm_handles {
	union {
		struct idr layout;
		struct {
			struct mtx lock;
			RB_HEAD(drm_handle_tree, drm_handle) tree;
			unsigned hint;
		};
	};
};
void drm_handles_init(struct drm_handles *);
void drm_handles_destroy(struct drm_handles *);
struct drm_handle *drm_handle_prepare(void);
int drm_handle_commit(struct drm_handles *, void *, unsigned, unsigned,
    struct drm_handle *);
int drm_handle_alloc(struct drm_handles *, void *, unsigned, unsigned, int);
void *drm_handle_remove(struct drm_handles *, unsigned);
void *drm_handle_replace(struct drm_handles *, void *, unsigned);
void *drm_handle_find(struct drm_handles *, unsigned);
void *drm_handle_next(struct drm_handles *, int *);
int drm_handle_walk(struct drm_handles *, int (*)(int, void *, void *), void *);
#define drm_handle_each(t, v, id) \
	for ((id) = 0; ((v) = drm_handle_next(t, &(id))) != NULL; \
	    (id) = ((id) == INT_MAX ? -1 : (id) + 1))
#else
#define drm_handles idr
#define drm_handles_init idr_init
#define drm_handles_destroy idr_destroy
#define drm_handle_alloc idr_alloc
#define drm_handle_remove idr_remove
#define drm_handle_replace idr_replace
#define drm_handle_find idr_find
#define drm_handle_each idr_for_each_entry
#define drm_handle_walk idr_for_each
#endif
#endif
