/* SPDX-License-Identifier: MIT */
#ifndef TTM_WARN_H
#define TTM_WARN_H
#ifdef DRM_NATIVE_FREEBSD

#include <linux/kernel.h>

void ttm_warn_site(const char *, const char *, unsigned int);

#undef WARN_ON
#undef WARN_ON_ONCE
#define WARN_ON(condition) ({						\
	bool __ttm_bad = !!(condition);					\
	if (unlikely(__ttm_bad))					\
		ttm_warn_site(#condition, __FILE__, __LINE__);		\
	unlikely(__ttm_bad);						\
})
/* Only the diagnostic is once-only. Every caller gets its own result. */
#define WARN_ON_ONCE(condition) ({					\
	static unsigned int __ttm_emitted;				\
	bool __ttm_bad = !!(condition);					\
	if (unlikely(__ttm_bad) &&					\
	    atomic_cmpset_int(&__ttm_emitted, 0, 1))			\
		ttm_warn_site(#condition, __FILE__, __LINE__);		\
	unlikely(__ttm_bad);						\
})
#endif
#endif
