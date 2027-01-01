/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_REPORT_H
#define DRM_FREEBSD_REPORT_H
#include_next <linux/seq_file.h>
#ifdef DRM_NATIVE_FREEBSD
int drm_report_open(struct linux_file *, int (*)(struct seq_file *, void *),
    void *, size_t);
ssize_t drm_report_read(struct linux_file *, char *, size_t, off_t *);
off_t drm_report_seek(struct linux_file *, off_t, int);
int drm_report_close(struct vnode *, struct linux_file *);
int drm_report_append(struct seq_file *, const void *, size_t);
void drm_report_printf(struct seq_file *, const char *, ...);
void drm_report_vprintf(struct seq_file *, const char *, va_list);
#define single_open(f,show,d) drm_report_open(f,show,d,0)
#define single_open_size(f,show,d,n) drm_report_open(f,show,d,n)
#define single_release drm_report_close
#define seq_read drm_report_read
#define seq_lseek drm_report_seek
#define seq_write drm_report_append
#undef seq_printf
#undef seq_vprintf
#define seq_printf drm_report_printf
#define seq_vprintf drm_report_vprintf
static inline void drm_report_char(struct seq_file *m, char ch)
{
	(void)drm_report_append(m, &ch, 1);
}
static inline void drm_report_string(struct seq_file *m, const char *str)
{
	(void)drm_report_append(m, str, strlen(str));
}
#define seq_putc drm_report_char
#define seq_puts drm_report_string
#endif
#endif
