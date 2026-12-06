/* Exercise a normal CPU-only PRIME sharing cycle on a patched i915 render node. */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <err.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include <drm.h>
#include <i915_drm.h>

/* FreeBSD drm-kmod's uapi/linux/dma-buf.h is not installed with libdrm. */
enum { SYNC_READ = 1, SYNC_WRITE = 2, SYNC_END = 4 };

static void
sync_access(int fd, uint64_t flags)
{
	if (ioctl(fd, _IOW('b', 0, uint64_t), &flags) < 0)
		err(1, "DMA_BUF_IOCTL_SYNC");
}

static int
export_handle(int render, uint32_t handle, uint32_t flags)
{
	struct drm_prime_handle prime = {
		.handle = handle,
		.flags = flags | DRM_CLOEXEC,
	};

	if (ioctl(render, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime) < 0)
		err(1, "PRIME export");
	return prime.fd;
}

int
main(int argc, char **argv)
{
	if (argc != 2)
		errx(1, "usage: %s /dev/dri/renderD128", argv[0]);

	long page = sysconf(_SC_PAGESIZE);
	if (page <= 0)
		errx(1, "invalid page size");

	int render = open(argv[1], O_RDWR | O_CLOEXEC);
	if (render < 0)
		err(1, "%s", argv[1]);
	struct drm_i915_gem_create gem = { .size = 2 * (uint64_t)page };
	if (ioctl(render, DRM_IOCTL_I915_GEM_CREATE, &gem) < 0)
		err(1, "i915 GEM create");

	int writer = export_handle(render, gem.handle, DRM_RDWR);
	int reader = export_handle(render, gem.handle, 0);
	int mode = fcntl(reader, F_GETFL);
	if (mode < 0 || (mode & O_ACCMODE) != O_RDONLY)
		errx(1, "expected read-only PRIME descriptor");

	unsigned char *both = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
	    MAP_SHARED, writer, 0);
	const unsigned char *second = mmap(NULL, page, PROT_READ, MAP_SHARED,
	    reader, page);
	if (both == MAP_FAILED || second == MAP_FAILED)
		err(1, "PRIME mmap");

	sync_access(writer, SYNC_WRITE);
	both[0] = 0x31;
	both[page] = 0x79;
	sync_access(writer, SYNC_END | SYNC_WRITE);

	struct drm_gem_close release = { .handle = gem.handle };
	if (ioctl(render, DRM_IOCTL_GEM_CLOSE, &release) < 0)
		err(1, "GEM close");
	close(render);
	close(writer);
	sync_access(reader, SYNC_READ);
	if (second[0] != 0x79 || both[0] != 0x31)
		errx(1, "PRIME mapping did not preserve offset or contents");
	sync_access(reader, SYNC_END | SYNC_READ);
	close(reader);
	if (munmap(both, 2 * page) || munmap((void *)second, page))
		err(1, "unmap");
	puts("PASS: shared i915 PRIME pages, read-only re-export and offset");
	return 0;
}
