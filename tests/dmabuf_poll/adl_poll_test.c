/* SPDX-License-Identifier: BSD-2-Clause */
/* CI-only KLD. Exercise the installed dma-buf fileops from kldload(2). */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/fcntl.h>
#include <sys/poll.h>
#include <sys/proc.h>
#include <sys/syscallsubr.h>
#include <sys/taskqueue.h>
#include <linux/device.h>
#include <linux/dma-buf.h>
#include <linux/dma-resv.h>

static void
release_buffer(struct dma_buf *db __unused)
{
}

static void
release_fence(struct dma_fence *fence __unused)
{
	/* Test owns the storage until the buffer and both fences are released. */
}

static const char *
fence_name(struct dma_fence *fence __unused)
{
	return ("adl_poll_test");
}

static const struct dma_buf_ops buffer_ops = { .release = release_buffer };
static const struct dma_fence_ops fence_ops = {
	.get_driver_name = fence_name, .get_timeline_name = fence_name,
	.release = release_fence,
};

static void
signal_test_fence(void *arg, int pending __unused)
{
	dma_fence_signal(arg);
}

static int
check_poll(int fd, short events, short expected, int seconds)
{
	struct timespec timeout = { .tv_sec = seconds };
	struct pollfd pfd = { .fd = fd, .events = events };
	int error;

	error = kern_poll_kfds(curthread, &pfd, 1, &timeout, NULL);
	if (error == 0 && pfd.revents != expected)
		error = EIO;
	if (error != 0)
		printf("adl_poll_test: requested %#x expected %#x got %#x, error %d\n",
		    events, expected, pfd.revents, error);
	return (error);
}

static int
test_poll(bool close_pending)
{
	struct dma_buf_export_info info = {
		.exp_name = "adl_poll_test", .ops = &buffer_ops,
		.size = PAGE_SIZE, .flags = O_RDWR,
	};
	struct dma_fence reader = {}, writer = {};
	struct timeout_task signal_task;
	struct dma_buf *db;
	spinlock_t lock;
	int fd, error;

	db = dma_buf_export(&info);
	if (IS_ERR(db))
		return (-PTR_ERR(db));
	fd = dma_buf_fd(db, O_RDWR);
	if (fd < 0) {
		dma_buf_put(db);
		return (-fd);
	}
	spin_lock_init(&lock);
	dma_fence_init(&writer, &fence_ops, &lock, dma_fence_context_alloc(1), 1);
	dma_fence_init(&reader, &fence_ops, &lock, dma_fence_context_alloc(1), 1);
	TIMEOUT_TASK_INIT(taskqueue_thread, &signal_task, 0, signal_test_fence, &writer);
	error = check_poll(fd, POLLIN | POLLOUT, POLLIN | POLLOUT, 0);
	if (error != 0)
		goto out;
	dma_resv_lock(db->resv, NULL);
	error = -dma_resv_reserve_fences(db->resv, 2);
	if (!error) {
		dma_resv_add_fence(db->resv, &writer, DMA_RESV_USAGE_WRITE);
		dma_resv_add_fence(db->resv, &reader, DMA_RESV_USAGE_READ);
	}
	dma_resv_unlock(db->resv);
	if (error != 0)
		goto out;
	error = check_poll(fd, POLLIN | POLLOUT, 0, 0);
	if (error != 0)
		goto out;
	taskqueue_enqueue_timeout(taskqueue_thread, &signal_task, MAX(1, hz / 10));
	error = check_poll(fd, POLLIN, POLLIN, 4);
	if (error == 0)
		error = check_poll(fd, POLLIN | POLLOUT, POLLIN, 0);
	if (error == 0)
		error = check_poll(fd, POLLOUT, 0, 0);
	if (error == 0 && !close_pending) {
		struct timeout_task finish_reader;

		TIMEOUT_TASK_INIT(taskqueue_thread, &finish_reader, 0, signal_test_fence, &reader);
		taskqueue_enqueue_timeout(taskqueue_thread, &finish_reader, MAX(1, hz / 10));
		error = check_poll(fd, POLLOUT, POLLOUT, 4);
		taskqueue_drain_timeout(taskqueue_thread, &finish_reader);
	}
out:
	taskqueue_drain_timeout(taskqueue_thread, &signal_task);
	/* Exercise last close both before and after the read fence signals. */
	kern_close(curthread, fd);
	dma_fence_signal(&reader);
	dma_fence_put(&reader);
	dma_fence_put(&writer);
	spin_lock_destroy(&lock);
	return (error);
}

/* Track resources held by an exporter across import retries. */
struct attach_state {
	struct sg_table table;
	int attachments, pins, mappings;
	bool refuse_pin, refuse_map;
};

static int
test_attach(struct dma_buf *db, struct dma_buf_attachment *a __unused)
{
	struct attach_state *s = db->priv;

	s->attachments++;
	return (0);
}

static void
test_detach(struct dma_buf *db, struct dma_buf_attachment *a __unused)
{
	struct attach_state *s = db->priv;

	s->attachments--;
}

static int
test_pin(struct dma_buf_attachment *a)
{
	struct attach_state *s = a->dmabuf->priv;

	if (s->refuse_pin)
		return (-ENOMEM);
	s->pins++;
	return (0);
}

static void
test_unpin(struct dma_buf_attachment *a)
{
	struct attach_state *s = a->dmabuf->priv;

	s->pins--;
}

static struct sg_table *
test_map(struct dma_buf_attachment *a, enum dma_data_direction dir __unused)
{
	struct attach_state *s = a->dmabuf->priv;

	if (s->refuse_map)
		return (NULL);
	s->mappings++;
	return (&s->table);
}

static void
test_unmap(struct dma_buf_attachment *a, struct sg_table *sg __unused,
    enum dma_data_direction dir __unused)
{
	struct attach_state *s = a->dmabuf->priv;

	s->mappings--;
}

static void
test_move(struct dma_buf_attachment *a __unused)
{
}

static int
test_attachment_retries(void)
{
	static const struct dma_buf_ops ops = {
		.attach = test_attach, .detach = test_detach, .pin = test_pin,
		.unpin = test_unpin, .map_dma_buf = test_map,
		.unmap_dma_buf = test_unmap, .release = release_buffer,
	};
	static const struct dma_buf_attach_ops importer = { .move_notify = test_move };
	static struct device dev;
	struct attach_state s = {};
	struct dma_buf_export_info info = {
		.exp_name = "adl_poll_test", .ops = &ops, .priv = &s,
		.size = PAGE_SIZE, .flags = O_RDWR,
	};
	struct dma_buf_attachment *a;
	struct sg_table *sg;
	struct dma_buf *db;
	int error = EIO;

	db = dma_buf_export(&info);
	if (IS_ERR(db))
		return (-PTR_ERR(db));
	s.refuse_pin = true;
	a = dma_buf_attach(db, &dev);
	if (!IS_ERR(a)) {
		dma_buf_detach(db, a);
		goto out;
	}
	if (PTR_ERR(a) != -ENOMEM || s.attachments || s.pins ||
	    !list_empty(&db->attachments))
		goto out;
	s.refuse_pin = false;
	a = dma_buf_dynamic_attach(db, &dev, &importer, NULL);
	if (IS_ERR(a))
		goto out;
	s.refuse_map = true;
	sg = dma_buf_map_attachment_unlocked(a, DMA_BIDIRECTIONAL);
	if (!IS_ERR(sg)) {
		dma_buf_unmap_attachment_unlocked(a, sg, DMA_BIDIRECTIONAL);
		goto detach;
	}
	if (PTR_ERR(sg) != -ENOMEM || s.pins || s.mappings)
		goto detach;
	s.refuse_map = false;
	sg = dma_buf_map_attachment_unlocked(a, DMA_BIDIRECTIONAL);
	if (IS_ERR(sg))
		goto detach;
	if (sg == &s.table && s.pins == 1 && s.mappings == 1 && s.attachments == 1)
		error = 0;
	dma_buf_unmap_attachment_unlocked(a, sg, DMA_BIDIRECTIONAL);
detach:
	dma_buf_detach(db, a);
out:
	if (s.attachments || s.pins || s.mappings || !list_empty(&db->attachments))
		error = EIO;
	dma_buf_put(db);
	return (error);
}

static int
poll_test_modevent(module_t mod __unused, int event, void *arg __unused)
{
	switch (event) {
	case MOD_LOAD:
		{
			int error = test_poll(true);

			if (error == 0)
				error = test_poll(false);
			if (error == 0) {
				printf("adl_poll_test: fence readiness and close passed\n");
				error = test_attachment_retries();
			}
			if (error == 0)
				printf("adl_poll_test: attach and map retry accounting passed\n");
			return (error);
		}
	case MOD_UNLOAD:
		return (0);
	default:
		return (EOPNOTSUPP);
	}
}
static moduledata_t poll_test_mod = {
	"adl_poll_test", poll_test_modevent, NULL
};
DECLARE_MODULE(adl_poll_test, poll_test_mod, SI_SUB_EXEC, SI_ORDER_ANY);
MODULE_DEPEND(adl_poll_test, dmabuf, 1, 1, 1);
