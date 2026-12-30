/* SPDX-License-Identifier: MIT */
/* Included after the execbuffer layout. All scratch memory belongs to one
 * ioctl. Never free a partially initialized fence or duplicate a reference.
 */
static void fb_fences_release(struct i915_execbuffer *eb)
{
	if (!eb->fences || eb->fences == eb->local_fences)
		return;
	free(eb->fences, M_I915EXEC);
}

static struct eb_fence *
fb_fences_reserve(struct i915_execbuffer *eb, size_t count)
{
	size_t capacity = ARRAY_SIZE(eb->local_fences);
	struct eb_fence *f;

	if (count > UINT_MAX || count > SIZE_MAX / sizeof(*f))
		return NULL;
	if (count <= eb->fence_capacity)
		return eb->fences;
	if (count <= capacity) {
		eb->fence_capacity = capacity;
		return eb->local_fences;
	}
	/* Bound spare capacity and nonblocking allocations. Large arrays
	 * require virtual contiguity only, never physically contiguous DMA.
	 */
	while (capacity < count && capacity < 2048)
		capacity *= 2;
	f = capacity >= count ? mallocarray(capacity, sizeof(*f),
					    M_I915EXEC, M_NOWAIT) : NULL;
	if (!f) {
		capacity = count;
		/* Allow reclaim for bounded requests only. Never force
		 * an unbounded allocation from a user-controlled count. */
		f = mallocarray(count, sizeof(*f), M_I915EXEC,
		    count <= 64 * PAGE_SIZE / sizeof(*f) ? M_WAITOK : M_NOWAIT);
		if (!f)
			return NULL;
	}
	if (eb->num_fences)
		memcpy(f, eb->fences, eb->num_fences * sizeof(*f));
	fb_fences_release(eb);
	eb->fence_capacity = capacity;
	return f;
}

static inline int fb_exec_copy(void *, const void *, size_t);

struct fb_fence_reader {
	struct drm_i915_gem_exec_fence handles[8];
	u64 points[8];
	unsigned int next, end;
};

static int fb_fence_next(struct fb_fence_reader *r,
			 const struct drm_i915_gem_exec_fence *src,
			 const u64 *values, size_t left,
			 struct drm_i915_gem_exec_fence *handle, u64 *point)
{
	if (r->next == r->end) {
		size_t n = MIN(left, ARRAY_SIZE(r->handles));

		if ((uintptr_t)src < 0x10000UL + IOCPARM_MAX ||
		    (values && (uintptr_t)values < 0x10000UL + IOCPARM_MAX))
			n = 1;
		if (fb_exec_copy(r->handles, src, n * sizeof(*src)) ||
		    (point && fb_exec_copy(r->points, values, n * sizeof(*values))))
			return -EFAULT;
		r->next = 0;
		r->end = n;
	}
	*handle = r->handles[r->next];
	if (point)
		*point = r->points[r->next];
	r->next++;
	return 0;
}

/* LinuxKPI reserves the low ioctl argument window at 0x10000.
 * Keep translated addresses on the compatibility path. */
static inline int fb_exec_copy(void *dst, const void *src, size_t len)
{
	if ((uintptr_t)src < 0x10000UL + IOCPARM_MAX)
		return copy_from_user(dst, src, len) ? -EFAULT : 0;
	return copyin(src, dst, len) ? -EFAULT : 0;
}

static inline int fb_exec_store(u64 *dst, u64 value)
{
	if ((uintptr_t)dst < 0x10000UL + IOCPARM_MAX)
		return linux_copyout(&value, dst, sizeof(value));
	return copyout(&value, dst, sizeof(value)) ? -EFAULT : 0;
}
