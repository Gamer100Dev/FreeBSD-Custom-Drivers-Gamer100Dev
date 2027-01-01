/* i915_drv.c -- i830,i845,i855,i865,i915 driver -*- linux-c -*-
 */
/*
 *
 * Copyright 2003 Tungsten Graphics, Inc., Cedar Park, Texas.
 * All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sub license, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial portions
 * of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
 * IN NO EVENT SHALL TUNGSTEN GRAPHICS AND/OR ITS SUPPLIERS BE LIABLE FOR
 * ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 */

#include <linux/acpi.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/oom.h>
#include <linux/pci.h>
#include <linux/pm.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>
#include <linux/string_helpers.h>
#include <linux/vga_switcheroo.h>
#include <linux/vt.h>

#ifdef __FreeBSD__
#include <sys/sysctl.h>
#include <sys/sbuf.h>
#include "i915_acpi_native.h"
#endif

#include <drm/drm_aperture.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_managed.h>
#include <drm/drm_probe_helper.h>

#include "display/intel_acpi.h"
#include "display/intel_bw.h"
#include "display/intel_cdclk.h"
#include "display/intel_display_driver.h"
#include "display/intel_display.h"
#include "display/intel_dmc.h"
#include "display/intel_dp.h"
#include "display/intel_dpt.h"
#include "display/intel_encoder.h"
#include "display/intel_fbdev.h"
#include "display/intel_hotplug.h"
#include "display/intel_overlay.h"
#include "display/intel_pch_refclk.h"
#include "display/intel_pps.h"
#include "display/intel_sprite.h"
#include "display/skl_watermark.h"

#include "gem/i915_gem_context.h"
#include "gem/i915_gem_create.h"
#include "gem/i915_gem_dmabuf.h"
#include "gem/i915_gem_ioctls.h"
#include "gem/i915_gem_mman.h"
#include "gem/i915_gem_pm.h"
#include "gt/intel_gt.h"
#ifdef __FreeBSD__
#include "gt/uc/intel_guc_submission.h"
#endif
#include "gt/intel_gt_pm.h"
#include "gt/intel_gt_print.h"
#include "gt/intel_rc6.h"

#include "pxp/intel_pxp.h"
#include "pxp/intel_pxp_debugfs.h"
#include "pxp/intel_pxp_pm.h"

#include "soc/intel_dram.h"
#include "soc/intel_gmch.h"

#include "i915_debugfs.h"
#include "i915_driver.h"
#include "i915_pci.h"
#include "i915_drm_client.h"
#include "i915_drv.h"
#include <drm/drm_native_owner.h>
#include "i915_file_private.h"
#include "i915_getparam.h"
#include "i915_hwmon.h"
#include "i915_ioc32.h"
#include "i915_ioctl.h"
#include "i915_irq.h"
#include "i915_memcpy.h"
#include "i915_perf.h"
#include "i915_query.h"
#include "i915_suspend.h"
#include "i915_switcheroo.h"
#include "i915_sysfs.h"
#include "i915_utils.h"
#include "i915_vgpu.h"
#include "intel_clock_gating.h"
#include "intel_gvt.h"
#include "intel_memory_region.h"
#include "intel_pci_config.h"
#include "intel_pcode.h"
#include "intel_region_ttm.h"
#include "vlv_suspend.h"

#ifdef __FreeBSD__
#ifdef I915_FREEBSD_DIAG
#define I915_CUSTOM_OPTIONS "opts=fb-devfs,slpc-recheck,giant-wait,pipe-guard,fb-owner,fb-event,fb-map,fb-jobs,fb-report,fb-waitq,stream,fb-sleepq,abs-sync,scanout-clock,early-stop,slpc-pulse,fb-pager,fb-callout,fb-wait,fb-active,fb-fw,fb-ids,fb-slpc,fb-shmem,fb-g2h,fb-destroy,fb-ack,uc-stop,fb-vm,fb-defer,fb-complete,fb-ticks,fb-array,fb-ppgtt,fb-index,fb-fences,fb-copy,fb-rq,fb-large,fb-free,fb-hash,fb-uma,fb-exec,local-spin,native-retire,frame,paired-pm,relay,latency,pm-count,guc-pipe,ct-edge,exec-cache,pipeline,irq-route,vmgrab,sg-pages,wait-cache,rps-clock,gt-sysctl,wq-highpri,rps-diag build="
#else
#define I915_CUSTOM_OPTIONS "opts=fb-devfs,slpc-recheck,giant-wait,pipe-guard,fb-owner,fb-event,fb-map,fb-jobs,fb-report,fb-waitq,stream,fb-sleepq,abs-sync,scanout-clock,early-stop,slpc-pulse,fb-pager,fb-callout,fb-wait,fb-active,fb-fw,fb-ids,fb-slpc,fb-shmem,fb-g2h,fb-destroy,fb-ack,uc-stop,fb-vm,fb-defer,fb-complete,fb-ticks,fb-array,fb-ppgtt,fb-index,fb-fences,fb-copy,fb-rq,fb-large,fb-free,fb-hash,fb-uma,fb-exec,local-spin,native-retire,frame,paired-pm,relay,latency,pm-count,guc-pipe,ct-edge,exec-cache,pipeline,irq-route,vmgrab,sg-pages,wait-cache,rps-clock,gt-sysctl,wq-highpri build="
#endif
static char i915_custom_build[] =
	"6.12.110_3+fb-native.r035 drm-base=0cd627d freebsd=b003468+tasklet "
	I915_CUSTOM_OPTIONS __DATE__;
int i915_pipe_guard = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_pipe_guard, CTLFLAG_RWTUN,
    &i915_pipe_guard, 0, "ADL-P fixed refresh atomic update guard (0 uses legacy timing)");
int i915_precise_vblank;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_precise_vblank, CTLFLAG_RDTUN,
    &i915_precise_vblank, 0, "Use precise monotonic scanout timestamps");
SYSCTL_STRING(_hw_dri, OID_AUTO, i915_custom_build, CTLFLAG_RD,
	    i915_custom_build, 0, "Custom i915 driver build identity");
#endif

#ifdef __FreeBSD__
#include <sys/sx.h>
#include "gt/intel_engine.h"
#include "gt/intel_gt_regs.h"
#include "i915_reg.h"
#include "gt/intel_rps.h"
#include "i915_native.h"

static struct sx native_lock;
SX_SYSINIT(i915_native_lock, &native_lock, "i915 native telemetry");
struct native_stats i915_native_stats;
struct native_interval i915_irq_batch_signal;
struct drm_i915_private *i915_native_device;
#include "i915_pipeline.h"
int i915_guc_coalesce = 1;
int i915_native_vm = 1;
int i915_async_reap = 1;
int i915_stream_reap = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_stream_reap, CTLFLAG_RW,
    &i915_stream_reap, 1, "Defer bounded cleanup for 16-32 MiB shmem creates");
unsigned int i915_prefault_pages = 64;
SYSCTL_UINT(_hw_dri, OID_AUTO, i915_prefault_pages, CTLFLAG_RW,
    &i915_prefault_pages, 0, "Maximum GEM fault pages (1..512, otherwise 64)");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_async_reap, CTLFLAG_RW,
	    &i915_async_reap, 1, "Leave bounded ADL-P shmem cleanup to GEM worker (1)");
int i915_native_exec = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_native_vm, CTLFLAG_RDTUN,
	    &i915_native_vm, 1, "Use FreeBSD VM and native SG blocks for ADL-P shmem");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_native_exec, CTLFLAG_RW,
	    &i915_native_exec, 1, "Use FreeBSD ADL-P execbuffer scratch pool");
int i915_exec_cache = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_guc_coalesce, CTLFLAG_RW,
	    &i915_guc_coalesce, 0, "Coalesce GuC incoming work kicks");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_exec_cache, CTLFLAG_RW,
	    &i915_exec_cache, 0, "Reuse small execbuffer scratch space");
int i915_prio_fast;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_prio_fast, CTLFLAG_RW,
	    &i915_prio_fast, 0, "Use cached highest priority queue on exact hit");
int i915_native_enabled;
int i915_native_detail;
static int i915_sample_punit;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_native_detail, CTLFLAG_RW,
	    &i915_native_detail, 0, "Add render intervals and event histograms to tracing");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_sample_punit, CTLFLAG_RW,
	    &i915_sample_punit, 0, "Read awake P-unit request during power snapshots");
int i915_slpc_burst_mhz;
int i915_slpc_burst_pid;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_slpc_burst_mhz, CTLFLAG_RW,
    &i915_slpc_burst_mhz, 0, "ADL-P GuC render pulse MHz (1..1100, otherwise off)");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_slpc_burst_pid, CTLFLAG_RW,
    &i915_slpc_burst_pid, 0, "Limit render pulses to submitting PID (0 for all)");
int i915_burst_mhz;
u64 i915_burst_hits;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_burst_mhz, CTLFLAG_RW,
	    &i915_burst_mhz, 0, "Experimental short idle restart MHz (1-1100, otherwise off)");
int i915_stage_timing = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_stage_timing, CTLFLAG_RW,
	    &i915_stage_timing, 1, "Time execbuffer stages and GuC registration during pipeline accounting");
int i915_local_spin;
int i915_native_retire;
int i915_guc_irq_tq;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_local_spin, CTLFLAG_RW,
	    &i915_local_spin, 0, "Use invariant local TSC for ADL-P short request waits");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_native_retire, CTLFLAG_RDTUN,
	    &i915_native_retire, 0, "Direct FreeBSD RCS0 retirement task");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_guc_irq_tq, CTLFLAG_RDTUN,
	    &i915_guc_irq_tq, 0, "Use dedicated FreeBSD IRQ queue for GuC render fences");
int i915_render_irq = 1;
SYSCTL_INT(_hw_dri, OID_AUTO, i915_render_irq, CTLFLAG_RDTUN,
	    &i915_render_irq, 0, "Use threaded IRQ queue for ADL-P Execlists render fences");
SYSCTL_INT(_hw_dri, OID_AUTO, i915_native_enabled, CTLFLAG_RW,
	    &i915_native_enabled, 0, "Sample i915 request and IRQ intervals");

static void frame_stop(void);

static void native_attach(struct drm_i915_private *i915)
{
	if (!IS_ALDERLAKE_P(i915))
		return;
	sx_xlock(&native_lock);
	if (!i915_native_device)
		WRITE_ONCE(i915_native_device, i915);
	sx_xunlock(&native_lock);
}

static void native_detach(struct drm_i915_private *i915)
{
	sx_xlock(&native_lock);
	if (i915_native_device == i915) {
		struct intel_guc_log *log = &to_gt(i915)->uc.guc.log;

		WRITE_ONCE(i915_native_device, NULL);
		frame_stop();
		if (intel_guc_log_relay_created(log))
			intel_guc_log_relay_close(log);
	}
	sx_xunlock(&native_lock);
}

/* Privileged pull snapshot. Do not advance the firmware consumer or
 * acknowledge a flush. Take only the contiguous tail before write_ptr.
 */
#include <sys/priv.h>
/* Quiescent readout only. The epoch prevents a previous capture's
 * asynchronous completions from joining the next session. */
#define FRAME_MAX 65536
struct frame_row {
	u64 ns, cookie, event, context, seqno, value, pid, tid;
};
static MALLOC_DEFINE(M_I915TRACE, "i915trace", "i915 frame tracing");
static struct frame_row *frame_rows;
static struct mtx frame_lock;
MTX_SYSINIT(i915_frame, &frame_lock, "i915 frame", MTX_SPIN);
static unsigned int frame_count, frame_epoch, frame_next, frame_lost;
int i915_frame_pid;

u64 i915_frame_open(void)
{
	u64 id = 0;

	mtx_lock_spin(&frame_lock);
	if (i915_frame_pid == curproc->p_pid && frame_next < FRAME_MAX)
		id = ((u64)frame_epoch << 32) | ++frame_next;
	else if (i915_frame_pid == curproc->p_pid)
		frame_lost++;
	mtx_unlock_spin(&frame_lock);
	return id;
}

void i915_frame_record(u64 id, unsigned int event, struct i915_request *rq, u64 value)
{
	struct frame_row row;

	if (!id || !READ_ONCE(i915_frame_pid))
		return;
	row.ns = native_now();
	row.cookie = id;
	row.event = event;
	row.context = rq ? rq->fence.context : 0;
	row.seqno = rq ? rq->fence.seqno : 0;
	row.value = value;
	row.pid = curproc->p_pid;
	row.tid = curthread->td_tid;
	mtx_lock_spin(&frame_lock);
	if (i915_frame_pid && (id >> 32) == frame_epoch) {
		if (frame_count < FRAME_MAX)
			frame_rows[frame_count++] = row;
		else
			frame_lost++;
	}
	mtx_unlock_spin(&frame_lock);
}

static int frame_ctl(SYSCTL_HANDLER_ARGS)
{
	int pid = 0, old, err = priv_check(curthread, PRIV_KMEM_READ);

	if (err)
		return err;
	if (req->newptr) {
		err = SYSCTL_IN(req, &pid, sizeof(pid));
		if (err || pid < 0)
			return err ? err : EINVAL;
	}
	sx_xlock(&native_lock);
	old = i915_frame_pid;
	if (arg2) {
		if (old)
			err = EBUSY;
		else if (arg2 == 1)
			err = SYSCTL_OUT(req, frame_rows, frame_count * sizeof(*frame_rows));
		else
			err = SYSCTL_OUT(req, &frame_lost, sizeof(frame_lost));
		goto out;
	}
	if (req->newptr) {
		if (pid && (!i915_native_device || old)) {
			err = old ? EBUSY : ENXIO;
			goto out;
		}
		if (pid && !frame_rows) {
			frame_rows = mallocarray(FRAME_MAX, sizeof(*frame_rows), M_I915TRACE, M_WAITOK | M_ZERO);
			if (!frame_rows) {
				err = ENOMEM;
				goto out;
			}
		}
		mtx_lock_spin(&frame_lock);
		if (pid) {
			frame_epoch++;
			frame_count = frame_next = frame_lost = 0;
		}
		WRITE_ONCE(i915_frame_pid, pid);
		mtx_unlock_spin(&frame_lock);
	}
	err = SYSCTL_OUT(req, &old, sizeof(old));
out:
	sx_xunlock(&native_lock);
	return err;
}
static void frame_stop(void)
{
	mtx_lock_spin(&frame_lock);
	WRITE_ONCE(i915_frame_pid, 0);
	frame_count = 0;
	mtx_unlock_spin(&frame_lock);
	free(frame_rows, M_I915TRACE);
	frame_rows = NULL;
}
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_frame_pid, CTLTYPE_INT | CTLFLAG_RW |
    CTLFLAG_SKIP | CTLFLAG_MPSAFE, NULL, 0, frame_ctl, "I", "Submission PID or 0 to freeze");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_frame_data, CTLTYPE_OPAQUE | CTLFLAG_RD |
    CTLFLAG_SKIP | CTLFLAG_MPSAFE, NULL, 1, frame_ctl, "S,frame_row", "Frozen request events");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_frame_lost, CTLTYPE_UINT | CTLFLAG_RD |
    CTLFLAG_SKIP | CTLFLAG_MPSAFE, NULL, 2, frame_ctl, "IU", "Dropped frame events");


static int native_log_tail(SYSCTL_HANDLER_ARGS)
{
	struct guc_log_buffer_state a, b;
	struct intel_guc_log *log;
	struct intel_guc *guc;
	struct sbuf *s;
	u8 bytes[512];
	size_t n, size, offset, i;
	int err;

	err = priv_check(curthread, PRIV_KMEM_READ);
	if (err)
		return err;
	if (!req->oldptr)
		return SYSCTL_OUT(req, NULL, 1200);

	sx_slock(&native_lock);
	err = ENXIO;
	if (!i915_native_device)
		goto out;
	guc = &to_gt(i915_native_device)->uc.guc;
	log = &guc->log;
	if (!intel_guc_is_ready(guc) || !log->buf_addr)
		goto out;
	size = intel_guc_get_log_buffer_size(log, GUC_DEBUG_LOG_BUFFER);
	offset = intel_guc_get_log_buffer_offset(log, GUC_DEBUG_LOG_BUFFER);
	memcpy(&a, log->buf_addr, sizeof(a));
	err = EIO;
	if (!size || a.write_ptr > size)
		goto out;
	n = min_t(size_t, sizeof(bytes), a.write_ptr);
	rmb();
	memcpy(bytes, (u8 *)log->buf_addr + offset + a.write_ptr - n, n);
	rmb();
	memcpy(&b, log->buf_addr, sizeof(b));
	err = memcmp(&a, &b, sizeof(a)) ? EAGAIN : 0;
out:
	sx_sunlock(&native_lock);
	if (err)
		return err;
	s = sbuf_new_auto();
	if (!s)
		return ENOMEM;
	sbuf_printf(s, "write=%u full_mod16=%u bytes=%zu hex=",
		    a.write_ptr, (unsigned int)a.buffer_full_cnt, n);
	for (i = 0; i < n; i++)
		sbuf_printf(s, "%02x", bytes[i]);
	err = sbuf_finish(s);
	if (!err)
		err = SYSCTL_OUT(req, sbuf_data(s), sbuf_len(s) + 1);
	sbuf_delete(s);
	return err;
}
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_guc_log_tail, CTLTYPE_STRING |
    CTLFLAG_RD | CTLFLAG_MPSAFE | CTLFLAG_SKIP, NULL, 0,
    native_log_tail, "A", "Privileged GuC debug log tail");

/* Privileged FIFO of complete GuC log snapshots. Serialize control with
 * native_detach. Never hold the producer mutex across user copyout.
 */
static int native_relay(SYSCTL_HANDLER_ARGS)
{
	struct intel_guc_log *log;
	struct intel_guc *guc;
	void *copy = NULL;
	size_t size = 0;
	int enabled, err = priv_check(curthread, PRIV_KMEM_READ);

	if (err)
		return err;
	if (arg2 == 0 && req->newptr) {
		err = SYSCTL_IN(req, &enabled, sizeof(enabled));
		if (err || (enabled != 0 && enabled != 1))
			return err ? err : EINVAL;
	}
	sx_xlock(&native_lock);
	if (!i915_native_device) {
		err = ENXIO;
		goto out;
	}
	guc = &to_gt(i915_native_device)->uc.guc;
	log = &guc->log;
	if (arg2 == 0) {
		int old = intel_guc_log_relay_created(log);

		if (req->newptr && old != enabled) {
			if (!enabled)
				intel_guc_log_relay_close(log);
			else if (!intel_guc_is_ready(guc))
				err = ENXIO;
			else {
				err = -intel_guc_log_relay_open(log);
				if (!err) {
					err = -intel_guc_log_relay_start(log);
					if (err)
						intel_guc_log_relay_close(log);
				}
			}
		}
		sx_xunlock(&native_lock);
		return err ? err : SYSCTL_OUT(req, &old, sizeof(old));
	}
	if (!intel_guc_log_relay_created(log)) {
		err = ENXIO;
		goto out;
	}
	mutex_lock(&log->relay.lock);
	if (arg2 == 2) {
		unsigned int dropped = log->relay.full_count;

		mutex_unlock(&log->relay.lock);
		sx_xunlock(&native_lock);
		return SYSCTL_OUT(req, &dropped, sizeof(dropped));
	}
	size = log->relay.stride;
	if (req->oldptr) {
		if (!log->relay.used)
			err = EAGAIN;
		else if (req->oldlen < size)
			err = ENOMEM;
		else {
			copy = malloc(size, M_I915TRACE, M_WAITOK);
			if (!copy)
				err = ENOMEM;
			else {
				memcpy(copy, log->relay.frames + log->relay.head * size, size);
				log->relay.head ^= 1;
				log->relay.used--;
			}
		}
	}
	mutex_unlock(&log->relay.lock);
out:
	sx_xunlock(&native_lock);
	if (!err)
		err = SYSCTL_OUT(req, copy, size);
	free(copy, M_I915TRACE);
	return err;
}
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_guc_relay, CTLTYPE_INT | CTLFLAG_RW |
    CTLFLAG_MPSAFE | CTLFLAG_SKIP, NULL, 0, native_relay, "I", "GuC log relay");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_guc_frame, CTLTYPE_OPAQUE | CTLFLAG_RD |
    CTLFLAG_MPSAFE | CTLFLAG_SKIP, NULL, 1, native_relay, "S,guc_frame", "GuC log frame");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_guc_drops, CTLTYPE_UINT | CTLFLAG_RD |
    CTLFLAG_MPSAFE | CTLFLAG_SKIP, NULL, 2, native_relay, "IU", "GuC log FIFO drops");

static void native_fw(struct sbuf *s, const char *name, struct intel_uc_fw *fw)
{
	const struct intel_uc_fw_ver *v = &fw->file_selected.ver;

	sbuf_printf(s, "%s=%s version=%u.%u.%u\n", name,
		    intel_uc_fw_status_repr(READ_ONCE(fw->__status)),
		    v->major, v->minor, v->patch);
}

static void native_firmware(struct sbuf *s, struct intel_gt *gt)
{
	struct drm_i915_private *i915 = gt->i915;
	struct intel_guc *g = &gt->uc.guc;
	struct intel_huc *h = &gt->uc.huc;
	struct intel_engine_cs *rcs = gt->engine[RCS0];
	struct pci_dev *pci = to_pci_dev(i915->drm.dev);
	const char *dmc = intel_dmc_native_path(i915);
	bool slpc = intel_uc_uses_guc_slpc(&gt->uc);

	sbuf_printf(s, "pci=%04x:%04x revision=%02x platform=ADL-P ip=%u.%u step=%s "
		    "requested_mask=%d lrc=%d preemption=%d semaphores=%d\n",
		    pci->vendor, pci->device, pci->revision, GRAPHICS_VER(i915),
		    RUNTIME_INFO(i915)->graphics.ip.rel, intel_step_name(INTEL_GRAPHICS_STEP(i915)),
		    i915_modparams.enable_guc, HAS_LOGICAL_RING_CONTEXTS(i915),
		    rcs && intel_engine_has_preemption(rcs), rcs && intel_engine_has_semaphores(rcs));
	sbuf_printf(s, "guc_file=%s huc_file=%s dmc_file=%s\n",
		    g->fw.file_selected.path ?: "none", h->fw.file_selected.path ?: "none",
		    dmc ?: "none");
	sbuf_printf(s, "guc_supported=%d guc_running=%d ct_enabled=%d guc_irq=%d "
		    "submission_supported=%d submission_selected=%d submission_init=%d "
		    "submission_enabled=%d submission_abi=%u.%u.%u outstanding_g2h=%d\n",
		    intel_guc_is_supported(g), intel_guc_is_fw_running(g),
		    intel_guc_ct_enabled(&g->ct), READ_ONCE(g->interrupts.enabled),
		    g->submission_supported, g->submission_selected,
		    READ_ONCE(g->submission_initialized), READ_ONCE(g->native.submission_enabled),
		    g->submission_version.major, g->submission_version.minor,
		    g->submission_version.patch, atomic_read(&g->outstanding_submission_g2h));
#define UC_STAT(x) sbuf_printf(s, #x "=%ju ", (uintmax_t)atomic_load_acq_64(&g->native.x))
	sbuf_printf(s, "guc_reset_attempts=%ju ", (uintmax_t)atomic_load_acq_64(&g->native.resets));
	UC_STAT(registrations);
	UC_STAT(registration_errors);
	UC_STAT(submission_errors);
	UC_STAT(ct_timeouts);
	UC_STAT(ct_replies);
	UC_STAT(ct_wait_ns);
#undef UC_STAT
	sbuf_printf(s, "\nslpc_supported=%d slpc_selected=%d slpc_running=%d "
		    "host_rps_enabled=%d pipeline_supported=%d\n",
		    intel_guc_slpc_is_supported(g), slpc, intel_guc_slpc_native_running(g),
		    !slpc && intel_rps_is_enabled(&gt->rps),
		    pipe_supported(gt));
	sbuf_printf(s, "pm_counted=%d pm_usage=%d pm_system_suspended=%d\n",
		    gt->i915->runtime_pm.kdev->power.lkpi_counted,
		    atomic_read(&gt->i915->runtime_pm.kdev->power.usage_count),
		    READ_ONCE(gt->i915->runtime_pm.kdev->power.lkpi_suspended));
}

static void native_interval_print(struct sbuf *s, const char *name,
				  struct native_interval *v)
{
	sbuf_printf(s, "%s_ns=%ju samples=%ju\n", name,
		    (uintmax_t)atomic_load_acq_64(&v->ns),
		    (uintmax_t)atomic_load_acq_64(&v->samples));
	if (READ_ONCE(i915_native_detail)) {
		unsigned int i;

		sbuf_printf(s, "hist_%s=", name);
		for (i = 0; i < I915_NATIVE_BINS; i++)
			sbuf_printf(s, "%s%ju", i ? "," : "",
				    (uintmax_t)atomic_load_acq_64(&v->bins[i]));
		sbuf_printf(s, "\n");
	}
}

/* ADL-P only. Report CAGF before any optional request-register access. */
static void native_power(struct sbuf *s, struct intel_gt *gt)
{
	struct intel_rps *rps = &gt->rps;
	struct intel_runtime_pm *rpm = gt->uncore->rpm;
	bool slpc = intel_uc_uses_guc_slpc(&gt->uc);
	int refs = atomic_read(&rpm->wakeref_count);
	bool awake = intel_gt_pm_is_awake(gt);
	intel_wakeref_t wf;
	u32 raw = 0, limits;
	int mhz = -1;
	bool acquired = false;

	with_intel_runtime_pm_if_in_use(rpm, wf) {
		acquired = true;
		raw = intel_rps_read_rpstat(rps);
		if (raw == U32_MAX) {
			atomic_add_64(&rps->native.bad_mmio, 1);
		} else {
			mhz = intel_gpu_freq(rps, REG_FIELD_GET(GEN12_CAGF_MASK, raw));
			if (!mhz)
				atomic_add_64(&rps->native.zero, 1);
		}
		limits = intel_uncore_read(gt->uncore, intel_gt_perf_limit_reasons_reg(gt));
		if (limits != U32_MAX)
			sbuf_printf(s, "throttle_mask=%u ",
				    (unsigned int)(limits & GT0_PERF_LIMIT_REASONS_MASK));
		if (gt->rc6.supported)
			sbuf_printf(s, "rc6_ns=%ju ", (uintmax_t)intel_rc6_residency_ns(
				    &gt->rc6, INTEL_RC6_RES_RC6));
		if (!slpc)
			sbuf_printf(s, "requested_mhz=%u ", intel_rps_get_requested_frequency(rps));
		if (awake && READ_ONCE(i915_sample_punit))
			sbuf_printf(s, "punit_mhz=%u ", intel_rps_read_punit_req_frequency(rps));
	}
	if (!acquired)
		atomic_add_64(&rps->native.no_ref, 1);
	sbuf_printf(s, "actual_mhz=%d valid=%d status=%s pm_acquired=%d ",
		    mhz, mhz > 0, !acquired ? "no_ref" : mhz < 0 ? "bad_mmio" :
		    mhz == 0 ? "zero_cagf" : "ok", acquired);
	if (acquired)
		sbuf_printf(s, "rpstat=0x%08x ", raw);
	sbuf_printf(s, "mono_ns=%ju burst_hits=%ju ", (uintmax_t)native_now(),
		    (uintmax_t)atomic_load_acq_64(&i915_burst_hits));
	if (!slpc && READ_ONCE(rps->last_freq) != (u8)-1)
		sbuf_printf(s, "last_set_mhz=%d ",
			    intel_gpu_freq(rps, READ_ONCE(rps->last_freq)));
	sbuf_printf(s, "gt_awake=%d rpm_refs=%d awake_ns=%ju slpc=%d rps_active=%d "
		    "timer=%d interrupts=%d min_mhz=%u max_mhz=%u boost_mhz=%u\n",
		    awake, intel_rpm_raw_wakeref_count(refs),
		    (uintmax_t)ktime_to_ns(intel_gt_get_awake_time(gt)), slpc,
		    intel_rps_is_active(rps), intel_rps_uses_timer(rps),
		    intel_rps_has_interrupts(rps), intel_rps_get_min_frequency(rps),
		    intel_rps_get_max_frequency(rps), intel_rps_get_boost_frequency(rps));
	if (slpc) {
		struct intel_guc_slpc *p = &gt->uc.guc.slpc;
		sbuf_printf(s, "slpc_pulses=%u slpc_expired=%u slpc_restores=%u\n",
		    READ_ONCE(p->pulse_posts), READ_ONCE(p->pulse_late),
		    READ_ONCE(p->floor_restores));

		sbuf_printf(s, "slpc_waiters=%d slpc_posts=%u slpc_posted_mhz=%u "
			    "slpc_errors=%u slpc_online=%d\n",
			    atomic_read(&p->num_waiters), READ_ONCE(p->num_boosts),
			    READ_ONCE(p->posted_boost), READ_ONCE(p->boost_errors),
			    READ_ONCE(p->boost_online));
		return;
	}
#define RPS_COUNT(field) (uintmax_t)atomic_load_acq_64(&rps->native.field)
	sbuf_printf(s, "samples=%ju up=%ju down=%ju irq=%ju changes=%ju parks=%ju "
		    "unparks=%ju no_ref=%ju bad_mmio=%ju zero=%ju\n",
		    RPS_COUNT(samples), RPS_COUNT(up), RPS_COUNT(down), RPS_COUNT(irq),
		    RPS_COUNT(changes), RPS_COUNT(parks), RPS_COUNT(unparks),
		    RPS_COUNT(no_ref), RPS_COUNT(bad_mmio), RPS_COUNT(zero));
#undef RPS_COUNT
}

static int native_read(SYSCTL_HANDLER_ARGS)
{
	struct native_stats *n = &i915_native_stats;
	struct drm_i915_private *i915;
	struct intel_engine_cs *engine;
	enum intel_engine_id id;
	struct intel_gt *gt;
	struct intel_rps *rps;
	intel_wakeref_t wf;
	struct sbuf *s;
	u64 queued, ready, dispatched, retired, skipped;
	bool host;
	int err;

	s = sbuf_new_auto();
	if (!s)
		return ENOMEM;
	sx_slock(&native_lock);
	i915 = i915_native_device;
	if (!i915) {
		sx_sunlock(&native_lock);
		sbuf_delete(s);
		return ENXIO;
	}
	gt = to_gt(i915);
	host = gt->submission_method == INTEL_SUBMISSION_ELSP;
	rps = &gt->rps;
	sbuf_printf(s, "backend=%s enable_guc=%d resets=%u wedged=%d guilty_requests=%ju\n",
		    gt->submission_method == INTEL_SUBMISSION_GUC ? "guc" :
		    gt->submission_method == INTEL_SUBMISSION_ELSP ? "execlists" : "ring",
		    i915->params.enable_guc, i915_reset_count(&i915->gpu_error),
		    intel_gt_is_wedged(gt), (uintmax_t)atomic_load_acq_64(&n->guilty));
	if (arg2 == 1) {
		native_power(s, gt);
	} else {
		native_fw(s, "guc", &gt->uc.guc.fw);
		native_fw(s, "huc", &gt->uc.huc.fw);
		with_intel_runtime_pm(&i915->runtime_pm, wf) {
			if (arg2 == 2)
				native_firmware(s, gt);
			sbuf_printf(s, "guc_ready=%d huc_authenticated=%d dmc_payload=%d dmc_version=%x\n",
				    intel_guc_is_ready(&gt->uc.guc),
				    intel_huc_is_used(&gt->uc.huc) &&
				    intel_huc_is_authenticated(&gt->uc.huc, INTEL_HUC_AUTH_BY_GUC),
				    intel_dmc_has_payload(i915), intel_dmc_native_version(i915));
			if (arg2 == 2 || intel_uc_uses_guc_slpc(&gt->uc))
				continue;
			sbuf_printf(s, "actual_mhz=%u requested_mhz=%u rpn_mhz=%d rp0_mhz=%d rc6_ns=%ju\n",
				    intel_rps_read_actual_frequency(rps),
				    intel_rps_get_requested_frequency(rps),
				    intel_gpu_freq(rps, rps->min_freq), intel_gpu_freq(rps, rps->rp0_freq),
				    (uintmax_t)intel_rc6_residency_ns(&gt->rc6, INTEL_RC6_RES_RC6));
		}
	}
	if (arg2 == 2) {
		sx_sunlock(&native_lock);
		goto finish;
	}
	/* GuC engine accounting can access MMIO. Preserve its PM guard. */
	with_intel_runtime_pm_if_in_use(&i915->runtime_pm, wf) {
		for_each_engine(engine, gt, id) {
			ktime_t now, busy;
			if (!intel_engine_supports_stats(engine)) {
				sbuf_printf(s, "%s busy_ns=unsupported\n", engine->name);
				continue;
			}
			busy = intel_engine_get_busy_time(engine, &now);
			sbuf_printf(s, "%s busy_ns=%jd at_ns=%jd resets=%u\n",
				    engine->name, (intmax_t)ktime_to_ns(busy),
				    (intmax_t)ktime_to_ns(now),
				    i915_reset_engine_count(&i915->gpu_error, engine));
		}
	}
	sx_sunlock(&native_lock);

	/* Monotone counters, sampled downstream first. No queue locks. */
	retired = atomic_load_acq_64(&n->retired);
	skipped = atomic_load_acq_64(&n->skipped);
	dispatched = atomic_load_acq_64(&n->dispatched);
	ready = atomic_load_acq_64(&n->ready);
	queued = atomic_load_acq_64(&n->queued);
	sbuf_printf(s, "submitted=%ju ", (uintmax_t)dispatched);
	sbuf_printf(s, "sampled_outstanding=%jd pending_dependencies=%jd ready_undispatched=%jd retired=%ju\n",
		    (intmax_t)(queued - retired), (intmax_t)(queued - ready),
		    (intmax_t)(ready - dispatched - skipped), (uintmax_t)retired);
	sbuf_printf(s, "heartbeat_stalls=%ju\n",
		    (uintmax_t)atomic_load_acq_64(&n->heartbeat_stalls));
	if (host)
		native_interval_print(s, "rps_work", &n->rps_work);
	native_interval_print(s, "dma_map", &n->dma_map);
	if (READ_ONCE(i915_native_detail)) {
		native_interval_print(s, "wait_sleep", &n->wait_sleep);
		native_interval_print(s, "flip_wait", &n->flip_wait);
		native_interval_print(s, "dispatch_retire", &n->dispatch_retire);
	}
	if (host && READ_ONCE(i915_native_detail)) {
		native_interval_print(s, "render_burst", &n->render_burst);
		native_interval_print(s, "render_idle", &n->render_idle);
		native_interval_print(s, "ready_idle", &n->ready_idle);
		native_interval_print(s, "kick_work", &n->kick_work);
	}
	native_interval_print(s, "dependencies", &n->dependencies);
	native_interval_print(s, "ready_to_dispatch", &n->submission);
	native_interval_print(s, "dispatch_to_breadcrumb", &n->dispatch_to_signal);
	native_interval_print(s, "irq_to_work", &n->irq_to_work);
	if (READ_ONCE(i915_native_detail))
		native_interval_print(s, "irq_batch_signal", &i915_irq_batch_signal);
	native_interval_print(s, "work_to_fence", &n->work_to_signal);
finish:
	err = sbuf_finish(s);
	if (!err)
		err = SYSCTL_OUT(req, sbuf_data(s), sbuf_len(s) + 1);
	sbuf_delete(s);
	return err;
}
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_power, CTLTYPE_STRING | CTLFLAG_RD |
	    CTLFLAG_MPSAFE, NULL, 1, native_read, "A", "Alder Lake-P RPS and idle snapshot");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_firmware, CTLTYPE_STRING | CTLFLAG_RD |
	    CTLFLAG_MPSAFE, NULL, 2, native_read, "A", "Alder Lake-P firmware and CT state");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_native, CTLTYPE_STRING | CTLFLAG_RD |
	    CTLFLAG_MPSAFE, NULL, 0, native_read, "A", "Alder Lake-P GT snapshot");
#endif

static const struct drm_driver i915_drm_driver;

static int i915_workqueues_init(struct drm_i915_private *dev_priv)
{
	/*
	 * The i915 workqueue is primarily used for batched retirement of
	 * requests (and thus managing bo) once the task has been completed
	 * by the GPU. i915_retire_requests() is called directly when we
	 * need high-priority retirement, such as waiting for an explicit
	 * bo.
	 *
	 * It is also used for periodic low-priority events, such as
	 * idle-timers and recording error state.
	 *
	 * All tasks on the workqueue are expected to acquire the dev mutex
	 * so there is no point in running more than one instance of the
	 * workqueue at any time.  Use an ordered one.
	 */
	dev_priv->wq = alloc_ordered_workqueue("i915", 0);
	if (dev_priv->wq == NULL)
		goto out_err;

	dev_priv->display.hotplug.dp_wq = alloc_ordered_workqueue("i915-dp", 0);
	if (dev_priv->display.hotplug.dp_wq == NULL)
		goto out_free_wq;

	/*
	 * The unordered i915 workqueue should be used for all work
	 * scheduling that do not require running in order, which used
	 * to be scheduled on the system_wq before moving to a driver
	 * instance due deprecation of flush_scheduled_work().
	 */
	dev_priv->unordered_wq = alloc_workqueue("i915-unordered", 0, 0);
	if (dev_priv->unordered_wq == NULL)
		goto out_free_dp_wq;

	return 0;

out_free_dp_wq:
	destroy_workqueue(dev_priv->display.hotplug.dp_wq);
out_free_wq:
	destroy_workqueue(dev_priv->wq);
out_err:
	drm_err(&dev_priv->drm, "Failed to allocate workqueues.\n");

	return -ENOMEM;
}

static void i915_workqueues_cleanup(struct drm_i915_private *dev_priv)
{
	destroy_workqueue(dev_priv->unordered_wq);
	destroy_workqueue(dev_priv->display.hotplug.dp_wq);
	destroy_workqueue(dev_priv->wq);
}

/*
 * We don't keep the workarounds for pre-production hardware, so we expect our
 * driver to fail on these machines in one way or another. A little warning on
 * dmesg may help both the user and the bug triagers.
 *
 * Our policy for removing pre-production workarounds is to keep the
 * current gen workarounds as a guide to the bring-up of the next gen
 * (workarounds have a habit of persisting!). Anything older than that
 * should be removed along with the complications they introduce.
 */
static void intel_detect_preproduction_hw(struct drm_i915_private *dev_priv)
{
	bool pre = false;

	pre |= IS_HASWELL_EARLY_SDV(dev_priv);
	pre |= IS_SKYLAKE(dev_priv) && INTEL_REVID(dev_priv) < 0x6;
	pre |= IS_BROXTON(dev_priv) && INTEL_REVID(dev_priv) < 0xA;
	pre |= IS_KABYLAKE(dev_priv) && INTEL_REVID(dev_priv) < 0x1;
	pre |= IS_GEMINILAKE(dev_priv) && INTEL_REVID(dev_priv) < 0x3;
	pre |= IS_ICELAKE(dev_priv) && INTEL_REVID(dev_priv) < 0x7;
	pre |= IS_TIGERLAKE(dev_priv) && INTEL_REVID(dev_priv) < 0x1;
	pre |= IS_DG1(dev_priv) && INTEL_REVID(dev_priv) < 0x1;
	pre |= IS_DG2_G10(dev_priv) && INTEL_REVID(dev_priv) < 0x8;
	pre |= IS_DG2_G11(dev_priv) && INTEL_REVID(dev_priv) < 0x5;
	pre |= IS_DG2_G12(dev_priv) && INTEL_REVID(dev_priv) < 0x1;

	if (pre) {
		drm_err(&dev_priv->drm, "This is a pre-production stepping. "
			  "It may not be fully functional.\n");
		add_taint(TAINT_MACHINE_CHECK, LOCKDEP_STILL_OK);
	}
}

static void sanitize_gpu(struct drm_i915_private *i915)
{
	if (!INTEL_INFO(i915)->gpu_reset_clobbers_display) {
		struct intel_gt *gt;
		unsigned int i;

		for_each_gt(gt, i915, i)
			intel_gt_reset_all_engines(gt);
	}
}

/**
 * i915_driver_early_probe - setup state not requiring device access
 * @dev_priv: device private
 *
 * Initialize everything that is a "SW-only" state, that is state not
 * requiring accessing the device or exposing the driver via kernel internal
 * or userspace interfaces. Example steps belonging here: lock initialization,
 * system memory allocation, setting up device specific attributes and
 * function hooks not requiring accessing the device.
 */
static int i915_driver_early_probe(struct drm_i915_private *dev_priv)
{
	int ret = 0;

	if (i915_inject_probe_failure(dev_priv))
		return -ENODEV;

	intel_device_info_runtime_init_early(dev_priv);

	intel_step_init(dev_priv);

	intel_uncore_mmio_debug_init_early(dev_priv);

	spin_lock_init(&dev_priv->irq_lock);
	spin_lock_init(&dev_priv->gpu_error.lock);

	mutex_init(&dev_priv->sb_lock);
	cpu_latency_qos_add_request(&dev_priv->sb_qos, PM_QOS_DEFAULT_VALUE);

	i915_memcpy_init_early(dev_priv);
	intel_runtime_pm_init_early(&dev_priv->runtime_pm);

	ret = i915_workqueues_init(dev_priv);
	if (ret < 0)
		return ret;

	ret = vlv_suspend_init(dev_priv);
	if (ret < 0)
		goto err_workqueues;

	ret = intel_region_ttm_device_init(dev_priv);
	if (ret)
		goto err_ttm;

	ret = intel_root_gt_init_early(dev_priv);
	if (ret < 0)
		goto err_rootgt;

	i915_gem_init_early(dev_priv);

	/* This must be called before any calls to HAS_PCH_* */
	intel_detect_pch(dev_priv);

	intel_irq_init(dev_priv);
	intel_display_driver_early_probe(dev_priv);
	intel_clock_gating_hooks_init(dev_priv);

	intel_detect_preproduction_hw(dev_priv);

	return 0;

err_rootgt:
	intel_region_ttm_device_fini(dev_priv);
err_ttm:
	vlv_suspend_cleanup(dev_priv);
err_workqueues:
	i915_workqueues_cleanup(dev_priv);
	return ret;
}

/**
 * i915_driver_late_release - cleanup the setup done in
 *			       i915_driver_early_probe()
 * @dev_priv: device private
 */
static void i915_driver_late_release(struct drm_i915_private *dev_priv)
{
	intel_irq_fini(dev_priv);
	intel_power_domains_cleanup(dev_priv);
	i915_gem_cleanup_early(dev_priv);
	intel_gt_driver_late_release_all(dev_priv);
	intel_region_ttm_device_fini(dev_priv);
	vlv_suspend_cleanup(dev_priv);
	i915_workqueues_cleanup(dev_priv);

	cpu_latency_qos_remove_request(&dev_priv->sb_qos);
	mutex_destroy(&dev_priv->sb_lock);

	i915_params_free(&dev_priv->params);
}

/**
 * i915_driver_mmio_probe - setup device MMIO
 * @dev_priv: device private
 *
 * Setup minimal device state necessary for MMIO accesses later in the
 * initialization sequence. The setup here should avoid any other device-wide
 * side effects or exposing the driver via kernel internal or user space
 * interfaces.
 */
static int i915_driver_mmio_probe(struct drm_i915_private *dev_priv)
{
	struct intel_gt *gt;
	int ret, i;

	if (i915_inject_probe_failure(dev_priv))
		return -ENODEV;

	ret = intel_gmch_bridge_setup(dev_priv);
	if (ret < 0)
		return ret;

	for_each_gt(gt, dev_priv, i) {
		ret = intel_uncore_init_mmio(gt->uncore);
		if (ret)
			return ret;

		ret = drmm_add_action_or_reset(&dev_priv->drm,
					       intel_uncore_fini_mmio,
					       gt->uncore);
		if (ret)
			return ret;
	}

	/* Try to make sure MCHBAR is enabled before poking at it */
	intel_gmch_bar_setup(dev_priv);
	intel_device_info_runtime_init(dev_priv);
	intel_display_device_info_runtime_init(dev_priv);

	for_each_gt(gt, dev_priv, i) {
		ret = intel_gt_init_mmio(gt);
		if (ret)
			goto err_uncore;
	}

	/* As early as possible, scrub existing GPU state before clobbering */
	sanitize_gpu(dev_priv);

	return 0;

err_uncore:
	intel_gmch_bar_teardown(dev_priv);

	return ret;
}

/**
 * i915_driver_mmio_release - cleanup the setup done in i915_driver_mmio_probe()
 * @dev_priv: device private
 */
static void i915_driver_mmio_release(struct drm_i915_private *dev_priv)
{
	intel_gmch_bar_teardown(dev_priv);
}

/**
 * i915_set_dma_info - set all relevant PCI dma info as configured for the
 * platform
 * @i915: valid i915 instance
 *
 * Set the dma max segment size, device and coherent masks.  The dma mask set
 * needs to occur before i915_ggtt_probe_hw.
 *
 * A couple of platforms have special needs.  Address them as well.
 *
 */
#ifdef __FreeBSD__
#include <linux/dma-private.h>
/* Probe only, before mappings exist. Publish new constraints only after
 * tag creation and successful destruction of the old idle tag. */
int
i915_dma_limit(struct device *dev, uint64_t limit, bool coherent)
{
	struct linux_dma_priv *p = dev->dma_priv;
	bus_dma_tag_t *slot, replacement;
	uint64_t *mask;
	int err;

	if (!p || !dma_supported(dev, limit))
		return -EIO;
	slot = coherent ? &p->dmat_coherent : &p->dmat;
	mask = coherent ? &p->dma_coherent_mask : &p->dma_mask;
	if (*slot && *mask == limit)
		return 0;
	err = bus_dma_tag_create(bus_get_dma_tag(dev->bsddev), 1, 0,
	    limit, BUS_SPACE_MAXADDR, NULL, NULL, BUS_SPACE_MAXSIZE, 1,
	    BUS_SPACE_MAXSIZE, 0, NULL, NULL, &replacement);
	if (err)
		return -err;
	if (*slot && (err = bus_dma_tag_destroy(*slot)) != 0) {
		bus_dma_tag_destroy(replacement);
		return -err;
	}
	*slot = replacement;
	*mask = limit;
	return 0;
}
#endif

static int i915_set_dma_info(struct drm_i915_private *i915)
{
	unsigned int mask_size = INTEL_INFO(i915)->dma_mask_size;
	int ret;

	GEM_BUG_ON(!mask_size);

	/*
	 * We don't have a max segment size, so set it to the max so sg's
	 * debugging layer doesn't complain
	 */
	dma_set_max_seg_size(i915->drm.dev, UINT_MAX);

#ifdef __FreeBSD__
	ret = i915_dma_limit(i915->drm.dev, DMA_BIT_MASK(mask_size), false);
#else
	ret = dma_set_mask(i915->drm.dev, DMA_BIT_MASK(mask_size));
#endif
	if (ret)
		goto mask_err;

	/* overlay on gen2 is broken and can't address above 1G */
	if (GRAPHICS_VER(i915) == 2)
		mask_size = 30;

	/*
	 * 965GM sometimes incorrectly writes to hardware status page (HWS)
	 * using 32bit addressing, overwriting memory if HWS is located
	 * above 4GB.
	 *
	 * The documentation also mentions an issue with undefined
	 * behaviour if any general state is accessed within a page above 4GB,
	 * which also needs to be handled carefully.
	 */
	if (IS_I965G(i915) || IS_I965GM(i915))
		mask_size = 32;

#ifdef __FreeBSD__
	ret = i915_dma_limit(i915->drm.dev, DMA_BIT_MASK(mask_size), true);
#else
	ret = dma_set_coherent_mask(i915->drm.dev, DMA_BIT_MASK(mask_size));
#endif
	if (ret)
		goto mask_err;

	return 0;

mask_err:
	drm_err(&i915->drm, "Can't set DMA mask/consistent mask (%d)\n", ret);
	return ret;
}

static int i915_pcode_init(struct drm_i915_private *i915)
{
	struct intel_gt *gt;
	int id, ret;

	for_each_gt(gt, i915, id) {
		ret = intel_pcode_init(gt->uncore);
		if (ret) {
			gt_err(gt, "intel_pcode_init failed %d\n", ret);
			return ret;
		}
	}

	return 0;
}

/**
 * i915_driver_hw_probe - setup state requiring device access
 * @dev_priv: device private
 *
 * Setup state that requires accessing the device, but doesn't require
 * exposing the driver via kernel internal or userspace interfaces.
 */
#ifdef DRM_NATIVE_FREEBSD
static int
i915_enable_msi(struct pci_dev *pdev)
{
	device_t dev = pdev->dev.bsddev;
	struct pci_devinfo *info = device_get_ivars(dev);
	struct resource_list_entry *entry;
	int count = 1, error;

	if (!info || pci_msi_count(dev) < 1)
		return -ENOSPC;
	error = pci_alloc_msi(dev, &count);
	if (error)
		return -error;
	entry = resource_list_find(&info->resources, SYS_RES_IRQ, 1);
	if (!entry || count != 1 || entry->start >= INT_MAX) {
		pci_release_msi(dev);
		return -ENXIO;
	}
	pdev->irq = entry->start;
	pdev->dev.irq_start = entry->start;
	pdev->dev.irq_end = entry->start + 1;
	pdev->msi_enabled = true;
	return 0;
}
#endif

static int i915_driver_hw_probe(struct drm_i915_private *dev_priv)
{
	struct intel_display *display = &dev_priv->display;
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	int ret;

	if (i915_inject_probe_failure(dev_priv))
		return -ENODEV;

	if (HAS_PPGTT(dev_priv)) {
		if (intel_vgpu_active(dev_priv) &&
		    !intel_vgpu_has_full_ppgtt(dev_priv)) {
			drm_err(&dev_priv->drm,
				"incompatible vGPU found, support for isolated ppGTT required\n");
			return -ENXIO;
		}
	}

	if (HAS_EXECLISTS(dev_priv)) {
		/*
		 * Older GVT emulation depends upon intercepting CSB mmio,
		 * which we no longer use, preferring to use the HWSP cache
		 * instead.
		 */
		if (intel_vgpu_active(dev_priv) &&
		    !intel_vgpu_has_hwsp_emulation(dev_priv)) {
			drm_err(&dev_priv->drm,
				"old vGPU host found, support for HWSP emulation required\n");
			return -ENXIO;
		}
	}

	/* needs to be done before ggtt probe */
	intel_dram_edram_detect(dev_priv);

	ret = i915_set_dma_info(dev_priv);
	if (ret)
		return ret;

	ret = i915_perf_init(dev_priv);
	if (ret)
		return ret;

	ret = i915_ggtt_probe_hw(dev_priv);
	if (ret)
		goto err_perf;

	ret = drm_aperture_remove_conflicting_pci_framebuffers(pdev, dev_priv->drm.driver);
	if (ret)
		goto err_ggtt;

	ret = i915_ggtt_init_hw(dev_priv);
	if (ret)
		goto err_ggtt;

	/*
	 * Make sure we probe lmem before we probe stolen-lmem. The BAR size
	 * might be different due to bar resizing.
	 */
	ret = intel_gt_tiles_init(dev_priv);
	if (ret)
		goto err_ggtt;

	ret = intel_memory_regions_hw_probe(dev_priv);
	if (ret)
		goto err_ggtt;

	ret = i915_ggtt_enable_hw(dev_priv);
	if (ret) {
		drm_err(&dev_priv->drm, "failed to enable GGTT\n");
		goto err_mem_regions;
	}

	pci_set_master(pdev);

	/* On the 945G/GM, the chipset reports the MSI capability on the
	 * integrated graphics even though the support isn't actually there
	 * according to the published specs.  It doesn't appear to function
	 * correctly in testing on 945G.
	 * This may be a side effect of MSI having been made available for PEG
	 * and the registers being closely associated.
	 *
	 * According to chipset errata, on the 965GM, MSI interrupts may
	 * be lost or delayed, and was defeatured. MSI interrupts seem to
	 * get lost on g4x as well, and interrupt delivery seems to stay
	 * properly dead afterwards. So we'll just disable them for all
	 * pre-gen5 chipsets.
	 *
	 * dp aux and gmbus irq on gen4 seems to be able to generate legacy
	 * interrupts even when in MSI mode. This results in spurious
	 * interrupt warnings if the legacy irq no. is shared with another
	 * device. The kernel then disables that interrupt source and so
	 * prevents the other device from working properly.
	 */
	if (GRAPHICS_VER(dev_priv) >= 5) {
#ifdef DRM_NATIVE_FREEBSD
		if (i915_enable_msi(pdev) < 0)
#else
		if (pci_enable_msi(pdev) < 0)
#endif
			drm_dbg(&dev_priv->drm, "can't enable MSI");
	}

	ret = intel_gvt_init(dev_priv);
	if (ret)
		goto err_msi;

	intel_opregion_setup(display);

	ret = i915_pcode_init(dev_priv);
	if (ret)
		goto err_opregion;

	/*
	 * Fill the dram structure to get the system dram info. This will be
	 * used for memory latency calculation.
	 */
	intel_dram_detect(dev_priv);

	intel_bw_init_hw(dev_priv);

	return 0;

err_opregion:
	intel_opregion_cleanup(display);
err_msi:
	if (pdev->msi_enabled)
		pci_disable_msi(pdev);
err_mem_regions:
	intel_memory_regions_driver_release(dev_priv);
err_ggtt:
	i915_ggtt_driver_release(dev_priv);
	i915_gem_drain_freed_objects(dev_priv);
	i915_ggtt_driver_late_release(dev_priv);
err_perf:
	i915_perf_fini(dev_priv);
	return ret;
}

/**
 * i915_driver_hw_remove - cleanup the setup done in i915_driver_hw_probe()
 * @dev_priv: device private
 */
static void i915_driver_hw_remove(struct drm_i915_private *dev_priv)
{
	struct intel_display *display = &dev_priv->display;
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);

	i915_perf_fini(dev_priv);

	intel_opregion_cleanup(display);

	if (pdev->msi_enabled)
		pci_disable_msi(pdev);
}

/**
 * i915_driver_register - register the driver with the rest of the system
 * @dev_priv: device private
 *
 * Perform any steps necessary to make the driver available via kernel
 * internal or userspace interfaces.
 */
static void i915_driver_register(struct drm_i915_private *dev_priv)
{
	struct intel_gt *gt;
	unsigned int i;

	i915_gem_driver_register(dev_priv);
	i915_pmu_register(dev_priv);

	intel_vgpu_register(dev_priv);

	/* Reveal our presence to userspace */
	if (drm_dev_register(&dev_priv->drm, 0)) {
		drm_err(&dev_priv->drm,
			"Failed to register driver for userspace access!\n");
		return;
	}

	i915_debugfs_register(dev_priv);
	i915_setup_sysfs(dev_priv);

	/* Depends on sysfs having been initialized */
	i915_perf_register(dev_priv);

	for_each_gt(gt, dev_priv, i)
		intel_gt_driver_register(gt);

	intel_pxp_debugfs_register(dev_priv->pxp);

	i915_hwmon_register(dev_priv);

	intel_display_driver_register(dev_priv);

	intel_power_domains_enable(dev_priv);
	intel_runtime_pm_enable(&dev_priv->runtime_pm);

#ifdef __linux__
	intel_register_dsm_handler();
#endif

#ifdef __FreeBSD__
	native_attach(dev_priv);
#endif
	if (i915_switcheroo_register(dev_priv))
		drm_err(&dev_priv->drm, "Failed to register vga switcheroo!\n");
}

/**
 * i915_driver_unregister - cleanup the registration done in i915_driver_regiser()
 * @dev_priv: device private
 */
static void i915_driver_unregister(struct drm_i915_private *dev_priv)
{
	struct intel_gt *gt;
	unsigned int i;

#ifdef __FreeBSD__
	native_detach(dev_priv);
#endif
	i915_switcheroo_unregister(dev_priv);

#ifdef __linux__
	intel_unregister_dsm_handler();
#endif

	intel_runtime_pm_disable(&dev_priv->runtime_pm);
	intel_power_domains_disable(dev_priv);

	intel_display_driver_unregister(dev_priv);

	intel_pxp_fini(dev_priv);

	for_each_gt(gt, dev_priv, i)
		intel_gt_driver_unregister(gt);

	i915_hwmon_unregister(dev_priv);

	i915_perf_unregister(dev_priv);
	i915_pmu_unregister(dev_priv);

	i915_teardown_sysfs(dev_priv);
	drm_dev_unplug(&dev_priv->drm);

	i915_gem_driver_unregister(dev_priv);
}

void
i915_print_iommu_status(struct drm_i915_private *i915, struct drm_printer *p)
{
	drm_printf(p, "iommu: %s\n",
		   str_enabled_disabled(i915_vtd_active(i915)));
}

static void i915_welcome_messages(struct drm_i915_private *dev_priv)
{
	if (drm_debug_enabled(DRM_UT_DRIVER)) {
		struct drm_printer p = drm_dbg_printer(&dev_priv->drm, DRM_UT_DRIVER,
						       "device info:");
		struct intel_gt *gt;
		unsigned int i;

		drm_printf(&p, "pciid=0x%04x rev=0x%02x platform=%s (subplatform=0x%x) gen=%i\n",
			   INTEL_DEVID(dev_priv),
			   INTEL_REVID(dev_priv),
			   intel_platform_name(INTEL_INFO(dev_priv)->platform),
			   intel_subplatform(RUNTIME_INFO(dev_priv),
					     INTEL_INFO(dev_priv)->platform),
			   GRAPHICS_VER(dev_priv));

		intel_device_info_print(INTEL_INFO(dev_priv),
					RUNTIME_INFO(dev_priv), &p);
		i915_print_iommu_status(dev_priv, &p);
		for_each_gt(gt, dev_priv, i)
			intel_gt_info_print(&gt->info, &p);
	}

	if (IS_ENABLED(CONFIG_DRM_I915_DEBUG))
		drm_info(&dev_priv->drm, "DRM_I915_DEBUG enabled\n");
	if (IS_ENABLED(CONFIG_DRM_I915_DEBUG_GEM))
		drm_info(&dev_priv->drm, "DRM_I915_DEBUG_GEM enabled\n");
	if (IS_ENABLED(CONFIG_DRM_I915_DEBUG_RUNTIME_PM))
		drm_info(&dev_priv->drm,
			 "DRM_I915_DEBUG_RUNTIME_PM enabled\n");
}

static struct drm_i915_private *
i915_driver_create(struct pci_dev *pdev, const struct pci_device_id *ent)
{
	const struct intel_device_info *match_info =
		(struct intel_device_info *)ent->driver_data;
	struct drm_i915_private *i915;

	/* FreeBSD releases PCI devres on final parent put. A parent
	 * action dropping the initial DRM ref would wait on the same
	 * parent ref that drm_dev_init acquired. Own it explicitly. */
	CTASSERT(offsetof(struct drm_i915_private, drm) == 0);
	i915 = (struct drm_i915_private *)drm_owner_alloc(&i915_drm_driver,
	    &pdev->dev, sizeof(*i915));
	if (IS_ERR(i915))
		return i915;

	pci_set_drvdata(pdev, &i915->drm);

	/* Device parameters start as a copy of module parameters. */
	i915_params_copy(&i915->params, &i915_modparams);

	/* Set up device info and initial runtime info. */
	intel_device_info_driver_create(i915, pdev->device, match_info);

	intel_display_device_probe(i915);

	return i915;
}

/**
 * i915_driver_probe - setup chip and create an initial config
 * @pdev: PCI device
 * @ent: matching PCI ID entry
 *
 * The driver probe routine has to do several things:
 *   - drive output discovery via intel_display_driver_probe()
 *   - initialize the memory manager
 *   - allocate initial config memory
 *   - setup the DRM framebuffer with the allocated memory
 */
int i915_driver_probe(struct pci_dev *pdev, const struct pci_device_id *ent)
{
	struct drm_i915_private *i915;
	int ret;

	ret = pci_enable_device(pdev);
	if (ret) {
		pr_err("Failed to enable graphics device: %pe\n", ERR_PTR(ret));
		return ret;
	}

	i915 = i915_driver_create(pdev, ent);
	if (IS_ERR(i915)) {
		pci_disable_device(pdev);
		return PTR_ERR(i915);
	}

	ret = i915_driver_early_probe(i915);
	if (ret < 0)
		goto out_pci_disable;

	disable_rpm_wakeref_asserts(&i915->runtime_pm);

	intel_vgpu_detect(i915);

	ret = intel_gt_probe_all(i915);
	if (ret < 0)
		goto out_runtime_pm_put;

	ret = i915_driver_mmio_probe(i915);
	if (ret < 0)
		goto out_runtime_pm_put;

	ret = i915_driver_hw_probe(i915);
	if (ret < 0)
		goto out_cleanup_mmio;

	ret = intel_display_driver_probe_noirq(i915);
	if (ret < 0)
		goto out_cleanup_hw;

	ret = intel_irq_install(i915);
	if (ret)
		goto out_cleanup_modeset;

	ret = intel_display_driver_probe_nogem(i915);
	if (ret)
		goto out_cleanup_irq;

	ret = i915_gem_init(i915);
	if (ret)
		goto out_cleanup_modeset2;

	ret = intel_pxp_init(i915);
	if (ret && ret != -ENODEV)
		drm_dbg(&i915->drm, "pxp init failed with %d\n", ret);

	ret = intel_display_driver_probe(i915);
	if (ret)
		goto out_cleanup_gem;

	i915_driver_register(i915);

	enable_rpm_wakeref_asserts(&i915->runtime_pm);

	i915_welcome_messages(i915);

#ifdef __FreeBSD__
	drm_info(&i915->drm, "Custom driver %s (upstream DRM 6.12.110_3)\n",
	    i915_custom_build);
#endif

	i915->do_release = true;

	return 0;

out_cleanup_gem:
	i915_gem_suspend(i915);
	i915_gem_driver_remove(i915);
	i915_gem_driver_release(i915);
out_cleanup_modeset2:
	/* FIXME clean up the error path */
	intel_display_driver_remove(i915);
	intel_irq_uninstall(i915);
	intel_display_driver_remove_noirq(i915);
	goto out_cleanup_modeset;
out_cleanup_irq:
	intel_irq_uninstall(i915);
out_cleanup_modeset:
	intel_display_driver_remove_nogem(i915);
out_cleanup_hw:
	i915_driver_hw_remove(i915);
	intel_memory_regions_driver_release(i915);
	i915_ggtt_driver_release(i915);
	i915_gem_drain_freed_objects(i915);
	i915_ggtt_driver_late_release(i915);
out_cleanup_mmio:
	i915_driver_mmio_release(i915);
out_runtime_pm_put:
	enable_rpm_wakeref_asserts(&i915->runtime_pm);
	i915_driver_late_release(i915);
out_pci_disable:
	pci_disable_device(pdev);
	i915_probe_error(i915, "Device initialization failed (%d)\n", ret);
	pci_set_drvdata(pdev, NULL);
	drm_dev_put(&i915->drm);
	return ret;
}

void i915_driver_remove(struct drm_i915_private *i915)
{
	intel_wakeref_t wakeref;

	wakeref = intel_runtime_pm_get(&i915->runtime_pm);

	i915_driver_unregister(i915);

	/* Flush any external code that still may be under the RCU lock */
	synchronize_rcu();

	i915_gem_suspend(i915);

	intel_gvt_driver_remove(i915);

	intel_display_driver_remove(i915);

	intel_irq_uninstall(i915);

	intel_display_driver_remove_noirq(i915);

	i915_reset_error_state(i915);
	i915_gem_driver_remove(i915);

	intel_display_driver_remove_nogem(i915);

	i915_driver_hw_remove(i915);

	intel_runtime_pm_put(&i915->runtime_pm, wakeref);
}

static void i915_driver_release(struct drm_device *dev)
{
	struct drm_i915_private *dev_priv = to_i915(dev);
	struct intel_runtime_pm *rpm = &dev_priv->runtime_pm;
	intel_wakeref_t wakeref;

	if (!dev_priv->do_release)
		return;

	wakeref = intel_runtime_pm_get(rpm);

	i915_gem_driver_release(dev_priv);

	intel_memory_regions_driver_release(dev_priv);
	i915_ggtt_driver_release(dev_priv);
	i915_gem_drain_freed_objects(dev_priv);
	i915_ggtt_driver_late_release(dev_priv);

	i915_driver_mmio_release(dev_priv);

	intel_runtime_pm_put(rpm, wakeref);

	intel_runtime_pm_driver_release(rpm);

	i915_driver_late_release(dev_priv);

	intel_display_device_remove(dev_priv);
}

static int i915_driver_open(struct drm_device *dev, struct drm_file *file)
{
	struct drm_i915_private *i915 = to_i915(dev);
	int ret;

	ret = i915_gem_open(i915, file);
	if (ret)
		return ret;

	return 0;
}

static void i915_driver_postclose(struct drm_device *dev, struct drm_file *file)
{
	struct drm_i915_file_private *file_priv = file->driver_priv;

	i915_gem_context_close(file);
	i915_drm_client_put(file_priv->client);

	kfree_rcu(file_priv, rcu);

	/* Catch up with all the deferred frees from "this" client */
	i915_gem_flush_free_objects(to_i915(dev));
}

void i915_driver_shutdown(struct drm_i915_private *i915)
{
#ifdef __FreeBSD__
	bool guc_drain = IS_ALDERLAKE_P(i915) &&
	    to_gt(i915)->submission_method == INTEL_SUBMISSION_GUC;

	native_detach(i915);
	if (guc_drain) {
		struct intel_gt *gt = to_gt(i915);

		/* Stop delayed frequency commands before runtime PM or the
		 * firmware transport can be taken down. Keep RX and G2H live. */
		drm_info(&i915->drm, "GuC shutdown stopping SLPC work\n");
		if (intel_uc_uses_guc_slpc(&gt->uc))
			intel_guc_slpc_pause_boost(&gt->uc.guc.slpc);
		drm_info(&i915->drm, "GuC shutdown disabling display\n");
	}
#endif
	disable_rpm_wakeref_asserts(&i915->runtime_pm);
	intel_runtime_pm_disable(&i915->runtime_pm);
	intel_power_domains_disable(i915);

	intel_fbdev_set_suspend(&i915->drm, FBINFO_STATE_SUSPENDED, true);
	if (HAS_DISPLAY(i915)) {
		drm_kms_helper_poll_disable(&i915->drm);
		intel_display_driver_disable_user_access(i915);

		drm_atomic_helper_shutdown(&i915->drm);
	}

	intel_dp_mst_suspend(i915);

#ifdef __FreeBSD__
	/*
	 * Let CT replies and final breadcrumbs run before masking GT IRQs.
	 * GEM suspend waits for GT idle and may need completion IRQs.
	 */
	if (guc_drain) {
		struct intel_gt *gt = to_gt(i915);
		struct intel_guc *guc = &gt->uc.guc;
		int idle, ack;

		/* A destroy pass can hold GT awake until a G2H is consumed.
		 * Start with both halves live, before GEM waits on wakerefs.
		 * GEM retirement can itself produce a final batch. */
		drm_info(&i915->drm, "GuC shutdown draining contexts before GEM\n");
		intel_guc_submission_flush_work(guc);
		i915_defer_drain(&guc->ct.receive_tasklet);
		guc_task_flush(i915_g2h_queue, &guc->ct.requests.worker);
		drm_info(&i915->drm, "GuC shutdown draining GEM before IRQ mask\n");
		i915_gem_suspend(i915);
		drm_info(&i915->drm, "GuC shutdown checking final replies\n");
		intel_guc_submission_flush_work(guc);
		i915_defer_drain(&guc->ct.receive_tasklet);
		guc_task_flush(i915_g2h_queue, &guc->ct.requests.worker);
		idle = intel_gt_wait_for_idle(gt, HZ / 2);
		ack = intel_guc_wait_for_pending_msg(guc,
			&guc->outstanding_submission_g2h, false, HZ / 2);
		guc_task_flush(i915_g2h_queue, &guc->ct.requests.worker);

		/* Normal shutdown never enters intel_gt_suspend_late(). Use
		 * its firmware handoff only after the final idle barrier. */
		if (idle || ack || atomic_read(&guc->outstanding_submission_g2h) ||
		    intel_gt_pm_is_awake(gt) || intel_gt_is_wedged(gt) ||
		    !intel_guc_is_ready(guc)) {
			drm_err(&i915->drm,
				"GuC shutdown not quiescent idle=%d ack=%d pending=%d awake=%d wedged=%d ready=%d\n",
				idle, ack, atomic_read(&guc->outstanding_submission_g2h),
				intel_gt_pm_is_awake(gt), intel_gt_is_wedged(gt),
				intel_guc_is_ready(guc));
		} else {
			drm_info(&i915->drm, "GuC shutdown suspending firmware\n");
			intel_uc_suspend(&gt->uc);
			/* GuC interrupts are synchronized by sanitize. */
			i915_defer_drain(&guc->ct.receive_tasklet);
			guc_task_flush(i915_g2h_queue, &guc->ct.requests.worker);
			drm_info(&i915->drm, "GuC shutdown CT workers drained\n");
		}
	}
#endif
#ifdef __FreeBSD__
	if (guc_drain)
		drm_info(&i915->drm, "GuC shutdown masking interrupts\n");
#endif
	intel_runtime_pm_disable_interrupts(i915);
	intel_hpd_cancel_work(i915);

	if (HAS_DISPLAY(i915))
		intel_display_driver_suspend_access(i915);

	intel_encoder_suspend_all(&i915->display);
	intel_encoder_shutdown_all(&i915->display);

	intel_dmc_suspend(i915);

#ifdef __FreeBSD__
	if (!guc_drain)
#endif
		i915_gem_suspend(i915);

	/*
	 * The only requirement is to reboot with display DC states disabled,
	 * for now leaving all display power wells in the INIT power domain
	 * enabled.
	 *
	 * TODO:
	 * - unify the pci_driver::shutdown sequence here with the
	 *   pci_driver.driver.pm.poweroff,poweroff_late sequence.
	 * - unify the driver remove and system/runtime suspend sequences with
	 *   the above unified shutdown/poweroff sequence.
	 */
	intel_power_domains_driver_remove(i915);
	enable_rpm_wakeref_asserts(&i915->runtime_pm);

	intel_runtime_pm_driver_last_release(&i915->runtime_pm);
}

static bool suspend_to_idle(struct drm_i915_private *dev_priv)
{
#if IS_ENABLED(CONFIG_ACPI_SLEEP)
#ifdef DRM_NATIVE_FREEBSD
	return i915_acpi_idle_target();
#else
	if (acpi_target_system_state() < ACPI_STATE_S3)
		return true;
#endif
#endif
	return false;
}

static void i915_drm_complete(struct drm_device *dev)
{
	struct drm_i915_private *i915 = to_i915(dev);

	intel_pxp_resume_complete(i915->pxp);
}

static int i915_drm_prepare(struct drm_device *dev)
{
	struct drm_i915_private *i915 = to_i915(dev);

	intel_pxp_suspend_prepare(i915->pxp);

	/*
	 * NB intel_display_driver_suspend() may issue new requests after we've
	 * ostensibly marked the GPU as ready-to-sleep here. We need to
	 * split out that work and pull it forward so that after point,
	 * the GPU is not woken again.
	 */
	return i915_gem_backup_suspend(i915);
}

static int i915_drm_suspend(struct drm_device *dev)
{
	struct drm_i915_private *dev_priv = to_i915(dev);
	struct intel_display *display = &dev_priv->display;
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	pci_power_t opregion_target_state;

#ifdef __FreeBSD__
	native_detach(dev_priv);
#endif
	disable_rpm_wakeref_asserts(&dev_priv->runtime_pm);

	/* We do a lot of poking in a lot of registers, make sure they work
	 * properly. */
	intel_power_domains_disable(dev_priv);
	intel_fbdev_set_suspend(dev, FBINFO_STATE_SUSPENDED, true);
	if (HAS_DISPLAY(dev_priv)) {
		drm_kms_helper_poll_disable(dev);
		intel_display_driver_disable_user_access(dev_priv);
	}

	pci_save_state(pdev);

	intel_display_driver_suspend(dev_priv);

	intel_dp_mst_suspend(dev_priv);

	intel_runtime_pm_disable_interrupts(dev_priv);
	intel_hpd_cancel_work(dev_priv);

	if (HAS_DISPLAY(dev_priv))
		intel_display_driver_suspend_access(dev_priv);

	intel_encoder_suspend_all(&dev_priv->display);

	/* Must be called before GGTT is suspended. */
	intel_dpt_suspend(dev_priv);
	i915_ggtt_suspend(to_gt(dev_priv)->ggtt);

	i915_save_display(dev_priv);

	opregion_target_state = suspend_to_idle(dev_priv) ? PCI_D1 : PCI_D3cold;
	intel_opregion_suspend(display, opregion_target_state);

	dev_priv->suspend_count++;

	intel_dmc_suspend(dev_priv);

	enable_rpm_wakeref_asserts(&dev_priv->runtime_pm);

	i915_gem_drain_freed_objects(dev_priv);

	return 0;
}

static int i915_drm_suspend_late(struct drm_device *dev, bool hibernation)
{
	struct drm_i915_private *dev_priv = to_i915(dev);
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	struct intel_runtime_pm *rpm = &dev_priv->runtime_pm;
	struct intel_gt *gt;
	int ret, i;
	bool s2idle = !hibernation && suspend_to_idle(dev_priv);

	disable_rpm_wakeref_asserts(rpm);

	intel_pxp_suspend(dev_priv->pxp);

	i915_gem_suspend_late(dev_priv);

	for_each_gt(gt, dev_priv, i)
		intel_uncore_suspend(gt->uncore);

	intel_power_domains_suspend(dev_priv, s2idle);

	intel_display_power_suspend_late(dev_priv);

	ret = vlv_suspend_complete(dev_priv);
	if (ret) {
		drm_err(&dev_priv->drm, "Suspend complete failed: %d\n", ret);
		intel_power_domains_resume(dev_priv);

		goto out;
	}

	pci_disable_device(pdev);
	/*
	 * During hibernation on some platforms the BIOS may try to access
	 * the device even though it's already in D3 and hang the machine. So
	 * leave the device in D0 on those platforms and hope the BIOS will
	 * power down the device properly. The issue was seen on multiple old
	 * GENs with different BIOS vendors, so having an explicit blacklist
	 * is inpractical; apply the workaround on everything pre GEN6. The
	 * platforms where the issue was seen:
	 * Lenovo Thinkpad X301, X61s, X60, T60, X41
	 * Fujitsu FSC S7110
	 * Acer Aspire 1830T
	 */
	if (!(hibernation && GRAPHICS_VER(dev_priv) < 6))
		pci_set_power_state(pdev, PCI_D3hot);

out:
	enable_rpm_wakeref_asserts(rpm);
	if (!dev_priv->uncore.user_forcewake_count)
		intel_runtime_pm_driver_release(rpm);

	return ret;
}

int i915_driver_suspend_switcheroo(struct drm_i915_private *i915,
				   pm_message_t state)
{
	int error;

	if (drm_WARN_ON_ONCE(&i915->drm, state.event != PM_EVENT_SUSPEND &&
			     state.event != PM_EVENT_FREEZE))
		return -EINVAL;

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	error = i915_drm_suspend(&i915->drm);
	if (error)
		return error;

	return i915_drm_suspend_late(&i915->drm, false);
}

static int i915_drm_resume(struct drm_device *dev)
{
	struct drm_i915_private *dev_priv = to_i915(dev);
	struct intel_display *display = &dev_priv->display;
	struct intel_gt *gt;
	int ret, i;

	disable_rpm_wakeref_asserts(&dev_priv->runtime_pm);

	ret = i915_pcode_init(dev_priv);
	if (ret)
		return ret;

	sanitize_gpu(dev_priv);

	ret = i915_ggtt_enable_hw(dev_priv);
	if (ret)
		drm_err(&dev_priv->drm, "failed to re-enable GGTT\n");

	i915_ggtt_resume(to_gt(dev_priv)->ggtt);

	for_each_gt(gt, dev_priv, i)
		if (GRAPHICS_VER(gt->i915) >= 8)
			setup_private_pat(gt);

	/* Must be called after GGTT is resumed. */
	intel_dpt_resume(dev_priv);

	intel_dmc_resume(dev_priv);

	i915_restore_display(dev_priv);
	intel_pps_unlock_regs_wa(display);

	intel_init_pch_refclk(dev_priv);

	/*
	 * Interrupts have to be enabled before any batches are run. If not the
	 * GPU will hang. i915_gem_init_hw() will initiate batches to
	 * update/restore the context.
	 *
	 * drm_mode_config_reset() needs AUX interrupts.
	 *
	 * Modeset enabling in intel_display_driver_init_hw() also needs working
	 * interrupts.
	 */
	intel_runtime_pm_enable_interrupts(dev_priv);

	if (HAS_DISPLAY(dev_priv))
		drm_mode_config_reset(dev);

	i915_gem_resume(dev_priv);

	intel_display_driver_init_hw(dev_priv);

	intel_clock_gating_init(dev_priv);

	if (HAS_DISPLAY(dev_priv))
		intel_display_driver_resume_access(dev_priv);

	intel_hpd_init(dev_priv);

	/* MST sideband requires HPD interrupts enabled */
	intel_dp_mst_resume(dev_priv);
	intel_display_driver_resume(dev_priv);

	if (HAS_DISPLAY(dev_priv)) {
		intel_display_driver_enable_user_access(dev_priv);
		drm_kms_helper_poll_enable(dev);
	}
	intel_hpd_poll_disable(dev_priv);

	intel_opregion_resume(display);

	intel_fbdev_set_suspend(dev, FBINFO_STATE_RUNNING, false);

	intel_power_domains_enable(dev_priv);

	intel_gvt_resume(dev_priv);

	enable_rpm_wakeref_asserts(&dev_priv->runtime_pm);
#ifdef __FreeBSD__
	native_attach(dev_priv);
#endif

	return 0;
}

static int i915_drm_resume_early(struct drm_device *dev)
{
	struct drm_i915_private *dev_priv = to_i915(dev);
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	struct intel_gt *gt;
	int ret, i;

	/*
	 * We have a resume ordering issue with the snd-hda driver also
	 * requiring our device to be power up. Due to the lack of a
	 * parent/child relationship we currently solve this with an early
	 * resume hook.
	 *
	 * FIXME: This should be solved with a special hdmi sink device or
	 * similar so that power domains can be employed.
	 */

	/*
	 * Note that we need to set the power state explicitly, since we
	 * powered off the device during freeze and the PCI core won't power
	 * it back up for us during thaw. Powering off the device during
	 * freeze is not a hard requirement though, and during the
	 * suspend/resume phases the PCI core makes sure we get here with the
	 * device powered on. So in case we change our freeze logic and keep
	 * the device powered we can also remove the following set power state
	 * call.
	 */
	ret = pci_set_power_state(pdev, PCI_D0);
	if (ret) {
		drm_err(&dev_priv->drm,
			"failed to set PCI D0 power state (%d)\n", ret);
		return ret;
	}

	/*
	 * Note that pci_enable_device() first enables any parent bridge
	 * device and only then sets the power state for this device. The
	 * bridge enabling is a nop though, since bridge devices are resumed
	 * first. The order of enabling power and enabling the device is
	 * imposed by the PCI core as described above, so here we preserve the
	 * same order for the freeze/thaw phases.
	 *
	 * TODO: eventually we should remove pci_disable_device() /
	 * pci_enable_enable_device() from suspend/resume. Due to how they
	 * depend on the device enable refcount we can't anyway depend on them
	 * disabling/enabling the device.
	 */
	if (pci_enable_device(pdev))
		return -EIO;

	pci_set_master(pdev);

	disable_rpm_wakeref_asserts(&dev_priv->runtime_pm);

	ret = vlv_resume_prepare(dev_priv, false);
	if (ret)
		drm_err(&dev_priv->drm,
			"Resume prepare failed: %d, continuing anyway\n", ret);

	for_each_gt(gt, dev_priv, i)
		intel_gt_resume_early(gt);

	intel_display_power_resume_early(dev_priv);

	intel_power_domains_resume(dev_priv);

	enable_rpm_wakeref_asserts(&dev_priv->runtime_pm);

	return ret;
}

int i915_driver_resume_switcheroo(struct drm_i915_private *i915)
{
	int ret;

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	ret = i915_drm_resume_early(&i915->drm);
	if (ret)
		return ret;

	return i915_drm_resume(&i915->drm);
}

static int i915_pm_prepare(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (!i915) {
		dev_err(kdev, "DRM not initialized, aborting suspend.\n");
		return -ENODEV;
	}

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

#ifdef __FreeBSD__
	/* Stop any log producer before GEM is quiesced. */
	native_detach(i915);
	int ret = i915_drm_prepare(&i915->drm);
	if (ret)
		native_attach(i915);
	return ret;
#else
	return i915_drm_prepare(&i915->drm);
#endif
}

static int i915_pm_suspend(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (!i915) {
		dev_err(kdev, "DRM not initialized, aborting suspend.\n");
		return -ENODEV;
	}

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	return i915_drm_suspend(&i915->drm);
}

static int i915_pm_suspend_late(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	/*
	 * We have a suspend ordering issue with the snd-hda driver also
	 * requiring our device to be power up. Due to the lack of a
	 * parent/child relationship we currently solve this with an late
	 * suspend hook.
	 *
	 * FIXME: This should be solved with a special hdmi sink device or
	 * similar so that power domains can be employed.
	 */
	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	return i915_drm_suspend_late(&i915->drm, false);
}

static int i915_pm_poweroff_late(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	return i915_drm_suspend_late(&i915->drm, true);
}

static int i915_pm_resume_early(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	return i915_drm_resume_early(&i915->drm);
}

static int i915_pm_resume(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return 0;

	return i915_drm_resume(&i915->drm);
}

static void i915_pm_complete(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);

	if (i915->drm.switch_power_state == DRM_SWITCH_POWER_OFF)
		return;

	i915_drm_complete(&i915->drm);
}

/* freeze: before creating the hibernation_image */
static int i915_pm_freeze(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);
	int ret;

	if (i915->drm.switch_power_state != DRM_SWITCH_POWER_OFF) {
		ret = i915_drm_suspend(&i915->drm);
		if (ret)
			return ret;
	}

	ret = i915_gem_freeze(i915);
	if (ret)
		return ret;

	return 0;
}

static int i915_pm_freeze_late(struct device *kdev)
{
	struct drm_i915_private *i915 = kdev_to_i915(kdev);
	int ret;

	if (i915->drm.switch_power_state != DRM_SWITCH_POWER_OFF) {
		ret = i915_drm_suspend_late(&i915->drm, true);
		if (ret)
			return ret;
	}

	ret = i915_gem_freeze_late(i915);
	if (ret)
		return ret;

	return 0;
}

/* thaw: called after creating the hibernation image, but before turning off. */
static int i915_pm_thaw_early(struct device *kdev)
{
	return i915_pm_resume_early(kdev);
}

static int i915_pm_thaw(struct device *kdev)
{
	return i915_pm_resume(kdev);
}

/* restore: called after loading the hibernation image. */
static int i915_pm_restore_early(struct device *kdev)
{
	return i915_pm_resume_early(kdev);
}

static int i915_pm_restore(struct device *kdev)
{
	return i915_pm_resume(kdev);
}

static int intel_runtime_suspend(struct device *kdev)
{
	struct drm_i915_private *dev_priv = kdev_to_i915(kdev);
	struct intel_display *display = &dev_priv->display;
	struct intel_runtime_pm *rpm = &dev_priv->runtime_pm;
#ifdef __linux__
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	struct pci_dev *root_pdev;
#endif
	struct intel_gt *gt;
	int ret, i;

	if (drm_WARN_ON_ONCE(&dev_priv->drm, !HAS_RUNTIME_PM(dev_priv)))
		return -ENODEV;

	drm_dbg(&dev_priv->drm, "Suspending device\n");

	disable_rpm_wakeref_asserts(rpm);

	/*
	 * We are safe here against re-faults, since the fault handler takes
	 * an RPM reference.
	 */
	i915_gem_runtime_suspend(dev_priv);

	intel_pxp_runtime_suspend(dev_priv->pxp);

	for_each_gt(gt, dev_priv, i)
		intel_gt_runtime_suspend(gt);

	intel_runtime_pm_disable_interrupts(dev_priv);

	for_each_gt(gt, dev_priv, i)
		intel_uncore_suspend(gt->uncore);

	intel_display_power_suspend(dev_priv);

	ret = vlv_suspend_complete(dev_priv);
	if (ret) {
		drm_err(&dev_priv->drm,
			"Runtime suspend failed, disabling it (%d)\n", ret);
		intel_uncore_runtime_resume(&dev_priv->uncore);

		intel_runtime_pm_enable_interrupts(dev_priv);

		for_each_gt(gt, dev_priv, i)
			intel_gt_runtime_resume(gt);

		enable_rpm_wakeref_asserts(rpm);

		return ret;
	}

	enable_rpm_wakeref_asserts(rpm);
	intel_runtime_pm_driver_release(rpm);

	if (intel_uncore_arm_unclaimed_mmio_detection(&dev_priv->uncore))
		drm_err(&dev_priv->drm,
			"Unclaimed access detected prior to suspending\n");

	/*
	 * FIXME: Temporary hammer to avoid freezing the machine on our DGFX
	 * This should be totally removed when we handle the pci states properly
	 * on runtime PM.
	 */
#ifdef __linux__
	root_pdev = pcie_find_root_port(pdev);
	if (root_pdev)
		pci_d3cold_disable(root_pdev);
#endif

	/*
	 * FIXME: We really should find a document that references the arguments
	 * used below!
	 */
	if (IS_BROADWELL(dev_priv)) {
		/*
		 * On Broadwell, if we use PCI_D1 the PCH DDI ports will stop
		 * being detected, and the call we do at intel_runtime_resume()
		 * won't be able to restore them. Since PCI_D3hot matches the
		 * actual specification and appears to be working, use it.
		 */
		intel_opregion_notify_adapter(display, PCI_D3hot);
	} else {
		/*
		 * current versions of firmware which depend on this opregion
		 * notification have repurposed the D1 definition to mean
		 * "runtime suspended" vs. what you would normally expect (D3)
		 * to distinguish it from notifications that might be sent via
		 * the suspend path.
		 */
		intel_opregion_notify_adapter(display, PCI_D1);
	}

	assert_forcewakes_inactive(&dev_priv->uncore);

	if (!IS_VALLEYVIEW(dev_priv) && !IS_CHERRYVIEW(dev_priv))
		intel_hpd_poll_enable(dev_priv);

	drm_dbg(&dev_priv->drm, "Device suspended\n");
	return 0;
}

static int intel_runtime_resume(struct device *kdev)
{
	struct drm_i915_private *dev_priv = kdev_to_i915(kdev);
	struct intel_display *display = &dev_priv->display;
	struct intel_runtime_pm *rpm = &dev_priv->runtime_pm;
#ifdef __linux__
	struct pci_dev *pdev = to_pci_dev(dev_priv->drm.dev);
	struct pci_dev *root_pdev;
#endif
	struct intel_gt *gt;
	int ret, i;

	if (drm_WARN_ON_ONCE(&dev_priv->drm, !HAS_RUNTIME_PM(dev_priv)))
		return -ENODEV;

	drm_dbg(&dev_priv->drm, "Resuming device\n");

	drm_WARN_ON_ONCE(&dev_priv->drm, atomic_read(&rpm->wakeref_count));
	disable_rpm_wakeref_asserts(rpm);

	intel_opregion_notify_adapter(display, PCI_D0);

#ifdef __linux__
	root_pdev = pcie_find_root_port(pdev);
	if (root_pdev)
		pci_d3cold_enable(root_pdev);
#endif

	if (intel_uncore_unclaimed_mmio(&dev_priv->uncore))
		drm_dbg(&dev_priv->drm,
			"Unclaimed access during suspend, bios?\n");

	intel_display_power_resume(dev_priv);

	ret = vlv_resume_prepare(dev_priv, true);

	for_each_gt(gt, dev_priv, i)
		intel_uncore_runtime_resume(gt->uncore);

	intel_runtime_pm_enable_interrupts(dev_priv);

	/*
	 * No point of rolling back things in case of an error, as the best
	 * we can do is to hope that things will still work (and disable RPM).
	 */
	for_each_gt(gt, dev_priv, i)
		intel_gt_runtime_resume(gt);

	intel_pxp_runtime_resume(dev_priv->pxp);

	/*
	 * On VLV/CHV display interrupts are part of the display
	 * power well, so hpd is reinitialized from there. For
	 * everyone else do it here.
	 */
	if (!IS_VALLEYVIEW(dev_priv) && !IS_CHERRYVIEW(dev_priv)) {
		intel_hpd_init(dev_priv);
		intel_hpd_poll_disable(dev_priv);
	}

	skl_watermark_ipc_update(dev_priv);

	enable_rpm_wakeref_asserts(rpm);

	if (ret)
		drm_err(&dev_priv->drm,
			"Runtime resume failed, disabling it (%d)\n", ret);
	else
		drm_dbg(&dev_priv->drm, "Device resumed\n");

	return ret;
}

const struct dev_pm_ops i915_pm_ops = {
	/*
	 * S0ix (via system suspend) and S3 event handlers [PMSG_SUSPEND,
	 * PMSG_RESUME]
	 */
	.prepare = i915_pm_prepare,
	.suspend = i915_pm_suspend,
	.suspend_late = i915_pm_suspend_late,
	.resume_early = i915_pm_resume_early,
	.resume = i915_pm_resume,
	.complete = i915_pm_complete,

	/*
	 * S4 event handlers
	 * @freeze, @freeze_late    : called (1) before creating the
	 *                            hibernation image [PMSG_FREEZE] and
	 *                            (2) after rebooting, before restoring
	 *                            the image [PMSG_QUIESCE]
	 * @thaw, @thaw_early       : called (1) after creating the hibernation
	 *                            image, before writing it [PMSG_THAW]
	 *                            and (2) after failing to create or
	 *                            restore the image [PMSG_RECOVER]
	 * @poweroff, @poweroff_late: called after writing the hibernation
	 *                            image, before rebooting [PMSG_HIBERNATE]
	 * @restore, @restore_early : called after rebooting and restoring the
	 *                            hibernation image [PMSG_RESTORE]
	 */
	.freeze = i915_pm_freeze,
	.freeze_late = i915_pm_freeze_late,
	.thaw_early = i915_pm_thaw_early,
	.thaw = i915_pm_thaw,
	.poweroff = i915_pm_suspend,
	.poweroff_late = i915_pm_poweroff_late,
	.restore_early = i915_pm_restore_early,
	.restore = i915_pm_restore,

	/* S0ix (via runtime suspend) event handlers */
	.runtime_suspend = intel_runtime_suspend,
	.runtime_resume = intel_runtime_resume,
};

#ifdef __FreeBSD__
/* Include wait ioctls from other threads of the selected DRM client.
 * Record command numbers and results only. Never copy ioctl arguments. */
static long
i915_fb_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	u64 id;
	long result;

	if (likely(!READ_ONCE(i915_frame_pid)) ||
	    READ_ONCE(i915_frame_pid) != curproc->p_pid)
		return drm_ioctl(file, cmd, arg);

	id = i915_frame_open();
	i915_frame_record(id, FR_IOCTL_BEGIN, NULL, cmd);
	result = drm_ioctl(file, cmd, arg);
	i915_frame_record(id, FR_IOCTL_END, NULL, (u64)result);
	return result;
}
#endif

static const struct file_operations i915_driver_fops = {
	.owner = THIS_MODULE,
	.open = drm_open,
	.release = drm_release_noglobal,
#ifdef __FreeBSD__
	.unlocked_ioctl = i915_fb_ioctl,
#else
	.unlocked_ioctl = drm_ioctl,
#endif
	.mmap = i915_gem_mmap,
	.poll = drm_poll,
	.read = drm_read,
	.compat_ioctl = i915_ioc32_compat_ioctl,
	.llseek = noop_llseek,
#ifdef CONFIG_PROC_FS
	.show_fdinfo = drm_show_fdinfo,
#endif
	.fop_flags = FOP_UNSIGNED_OFFSET,
};

static int
i915_gem_reject_pin_ioctl(struct drm_device *dev, void *data,
			  struct drm_file *file)
{
	return -ENODEV;
}

static const struct drm_ioctl_desc i915_ioctls[] = {
	DRM_IOCTL_DEF_DRV(I915_INIT, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_FLUSH, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_FLIP, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_BATCHBUFFER, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_IRQ_EMIT, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_IRQ_WAIT, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_GETPARAM, i915_getparam_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_SETPARAM, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_ALLOC, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_FREE, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_INIT_HEAP, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_CMDBUFFER, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_DESTROY_HEAP, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_SET_VBLANK_PIPE, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GET_VBLANK_PIPE, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_VBLANK_SWAP, drm_noop, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_HWS_ADDR, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_INIT, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_EXECBUFFER, drm_invalid_op, DRM_AUTH),
	DRM_IOCTL_DEF_DRV(I915_GEM_EXECBUFFER2_WR, i915_gem_execbuffer2_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_PIN, i915_gem_reject_pin_ioctl, DRM_AUTH|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_UNPIN, i915_gem_reject_pin_ioctl, DRM_AUTH|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_BUSY, i915_gem_busy_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_SET_CACHING, i915_gem_set_caching_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_GET_CACHING, i915_gem_get_caching_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_THROTTLE, i915_gem_throttle_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_ENTERVT, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_LEAVEVT, drm_noop, DRM_AUTH|DRM_MASTER|DRM_ROOT_ONLY),
	DRM_IOCTL_DEF_DRV(I915_GEM_CREATE, i915_gem_create_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_CREATE_EXT, i915_gem_create_ext_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_PREAD, i915_gem_pread_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_PWRITE, i915_gem_pwrite_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_MMAP, i915_gem_mmap_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_MMAP_OFFSET, i915_gem_mmap_offset_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_SET_DOMAIN, i915_gem_set_domain_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_SW_FINISH, i915_gem_sw_finish_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_SET_TILING, i915_gem_set_tiling_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_GET_TILING, i915_gem_get_tiling_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_GET_APERTURE, i915_gem_get_aperture_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GET_PIPE_FROM_CRTC_ID, intel_get_pipe_from_crtc_id_ioctl, 0),
	DRM_IOCTL_DEF_DRV(I915_GEM_MADVISE, i915_gem_madvise_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_OVERLAY_PUT_IMAGE, intel_overlay_put_image_ioctl, DRM_MASTER),
	DRM_IOCTL_DEF_DRV(I915_OVERLAY_ATTRS, intel_overlay_attrs_ioctl, DRM_MASTER),
	DRM_IOCTL_DEF_DRV(I915_SET_SPRITE_COLORKEY, intel_sprite_set_colorkey_ioctl, DRM_MASTER),
	DRM_IOCTL_DEF_DRV(I915_GET_SPRITE_COLORKEY, drm_noop, DRM_MASTER),
	DRM_IOCTL_DEF_DRV(I915_GEM_WAIT, i915_gem_wait_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_CONTEXT_CREATE_EXT, i915_gem_context_create_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_CONTEXT_DESTROY, i915_gem_context_destroy_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_REG_READ, i915_reg_read_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GET_RESET_STATS, i915_gem_context_reset_stats_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_USERPTR, i915_gem_userptr_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_CONTEXT_GETPARAM, i915_gem_context_getparam_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_CONTEXT_SETPARAM, i915_gem_context_setparam_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_PERF_OPEN, i915_perf_open_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_PERF_ADD_CONFIG, i915_perf_add_config_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_PERF_REMOVE_CONFIG, i915_perf_remove_config_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_QUERY, i915_query_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_VM_CREATE, i915_gem_vm_create_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(I915_GEM_VM_DESTROY, i915_gem_vm_destroy_ioctl, DRM_RENDER_ALLOW),
};

/*
 * Interface history:
 *
 * 1.1: Original.
 * 1.2: Add Power Management
 * 1.3: Add vblank support
 * 1.4: Fix cmdbuffer path, add heap destroy
 * 1.5: Add vblank pipe configuration
 * 1.6: - New ioctl for scheduling buffer swaps on vertical blank
 *      - Support vertical blank on secondary display pipe
 */
#define DRIVER_MAJOR		1
#define DRIVER_MINOR		6
#define DRIVER_PATCHLEVEL	0

static const struct drm_driver i915_drm_driver = {
	/* Don't use MTRRs here; the Xserver or userspace app should
	 * deal with them for Intel hardware.
	 */
	.driver_features =
	    DRIVER_GEM |
	    DRIVER_RENDER | DRIVER_MODESET | DRIVER_ATOMIC | DRIVER_SYNCOBJ |
	    DRIVER_SYNCOBJ_TIMELINE,
	.release = i915_driver_release,
	.open = i915_driver_open,
	.postclose = i915_driver_postclose,
	.show_fdinfo = PTR_IF(IS_ENABLED(CONFIG_PROC_FS), i915_drm_client_fdinfo),

	.gem_prime_import = i915_gem_prime_import,

	.dumb_create = i915_gem_dumb_create,
	.dumb_map_offset = i915_gem_dumb_mmap_offset,

	.ioctls = i915_ioctls,
	.num_ioctls = ARRAY_SIZE(i915_ioctls),
	.fops = &i915_driver_fops,
	.name = DRIVER_NAME,
	.desc = DRIVER_DESC,
	.date = DRIVER_DATE,
	.major = DRIVER_MAJOR,
	.minor = DRIVER_MINOR,
	.patchlevel = DRIVER_PATCHLEVEL,
};
