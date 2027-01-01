# Intel Alder Lake graphics on FreeBSD

## What “native” means in DRM-NATIVE r035

**FreeBSD owns the running driver.** On FreeBSD 15.2-RELEASE amd64, the kernel loads `i915kms.ko` and its dependencies as FreeBSD kernel modules. The driver programs the Intel GPU and display hardware directly. You can run a FreeBSD desktop with this stack without a Linux kernel, a virtual machine or the Linux binary compatibility layer (Linuxulator).

**The five r035 modules checked on the reference machine had zero direct imports from either LinuxKPI module.** The system was running `/boot/kernel.drmnative-r035/kernel`. Neither `linuxkpi.ko` nor `linuxkpi_video.ko` appeared as a separately loaded module in `kldstat`.

### What the zero count covers

We compared each module's undefined symbols with the global symbols defined by each LinuxKPI binary. This checks exact symbol names, including names without a `linux_` or `lkpi_` prefix.

| r035 binary | Matches in `linuxkpi.ko` | Matches in `linuxkpi_video.ko` |
| --- | ---: | ---: |
| `i915kms.ko` | 0 | 0 |
| `drm.ko` | 0 | 0 |
| `ttm.ko` | 0 | 0 |
| `dmabuf.ko` | 0 | 0 |
| `lindebugfs.ko` | 0 | 0 |

The driver still uses [Linux-derived DRM code](../drivers/i915/README.md). The [i915 build](../drivers/i915/source/i915/Makefile) uses LinuxKPI headers, types and macros. Inline code can compile directly into a driver, and the custom kernel includes compatibility code. The symbol comparison cannot rule out either form of use or indirect dependencies. The driver also uses `lindebugfs.ko` for debugging interfaces.

To repeat the check on the installed r035 binaries, run this in FreeBSD sh. Each output row gives the consumer, provider and number of matching names. Treat any command error as an incomplete check.

```sh
(
    set -eu -o pipefail
    export LC_ALL=C
    cd /boot/kernel.drmnative-r035
    sysctl kern.bootfile
    kldstat
    tmp=$(mktemp -d)
    trap 'rm -f "$tmp/imports" "$tmp/exports"; rmdir "$tmp"' EXIT
    for driver in i915kms drm ttm dmabuf lindebugfs; do
        nm -gu "$driver.ko" | awk 'NF {print $NF}' | sort -u > "$tmp/imports"
        for provider in linuxkpi linuxkpi_video; do
            nm -g "$provider.ko" | awk 'NF == 3 && $2 != "U" {print $3}' |
                sort -u > "$tmp/exports"
            test -s "$tmp/imports" && test -s "$tmp/exports" || exit 1
            comm -12 "$tmp/imports" "$tmp/exports" |
                awk -v d="$driver" -v p="$provider" 'END {print d, p, NR}'
        done
    done
)
```

### Follow a frame from an application to the display

1. A FreeBSD OpenGL or Vulkan application uses a userspace driver such as Mesa. It can submit rendering work through a DRM render node such as `/dev/dri/renderD128`.
2. The DRM core handles the device interface. Intel i915 manages GPU objects and submits work to the GPU. Applications and the compositor can share a buffer using a DMA-BUF file descriptor.
3. The display server or compositor presents the result through kernel mode setting (KMS). The i915 display code configures the display engine to scan out a framebuffer. A render node alone cannot change display modes.

### Where r035 uses FreeBSD facilities

| Operation | Implementation in this tree |
| --- | --- |
| Map a shared graphics buffer into a process | The [DMA-BUF mapping path](../drivers/i915/source/drivers/dma-buf/dma-buf.c) checks write permissions, takes a reference to the FreeBSD VM object and calls `vm_mmap_object()` with the requested byte offset. If mapping fails, it releases the reference. This path handles supported system-memory buffers. |
| Wait until readers finish before freeing shared data | The [RCU adapter](../drivers/i915/source/interop/linux_rcu.c) calls into [fbreclaim](../drivers/i915/source/reclaim/fbreclaim.c). It tracks readers per CPU and uses FreeBSD locks and taskqueues for deferred work. Readers arriving after a bank switch do not prolong the wait for earlier readers. |
| Track which driver owns framebuffer memory | [fb_range.c](../drivers/i915/source/reclaim/fb_range.c) keeps physical address ranges in a shared list protected by a FreeBSD `sx` lock. Bus implementations can check claims against the same list. |

### Why the kernel and modules ship together

The [i915 module](../drivers/i915/source/drivers/gpu/drm/i915/i915_module.c) declares a dependency on `fbreclaim`. The [kernel preparation script](../drivers/i915/prepare-kernel.sh) adds that provider and framebuffer range tracking to GENERIC and updates the kernel's LinuxKPI and firmware code. Copying only `i915kms.ko` onto a stock kernel can leave dependencies unresolved.

The [module build](../drivers/i915/build.sh) produces four graphics modules (`dmabuf`, `ttm`, `drm`, `i915kms`) and three compatibility modules (`linuxkpi`, `linuxkpi_video`, `lindebugfs`). The latter three use the matching GENERIC build options. Intel firmware is loaded separately.

Follow the [r035 build, trial boot and recovery guide](../drivers/i915/README.md). After the trial boot, check the running system with these read-only commands.

```sh
sysctl kern.bootfile
kldstat -v | grep -Ei 'i915kms|drmn|dmabuf|ttm|linuxkpi|lindebugfs|fbreclaim'
ls -l /dev/dri/
dmesg | grep -Ei 'i915|drmn|GuC|HuC|DMC'
```

For the documented installation, expect `/boot/kernel.drmnative-r035/kernel`. Built-in providers can appear under the kernel in verbose `kldstat` output. Check for a render node and review device attachment and firmware messages. These checks do not establish which renderer a particular game selected or how fast it runs.

---

## Historical reference for FreeBSD 15.1

The remaining sections describe the earlier 15.1 port overlay and its tests. **Keep these patches and installation commands separate from the 15.2 r035 build.**

This patch set targets the amd64 graphics/drm-612-kmod port at drm_v6.12.110_1. The repository's boot log identifies the machine as Alder Lake-P GT2 and records successful DMC loading, GuC submission and HuC authentication. The memory changes cover integrated i915 devices on the relevant paths. An OpenGL or Vulkan client can reach them through the same kernel driver. The Mesa package and an application's shader-language rules are separate parts of the stack. [Machine log and Mesa findings](ALDER-LAKE-MESA.md) · [DRM source revision](https://github.com/freebsd/drm-kmod/tree/1d054ae55685c45c23aa86541427dfc72afa9ca1) · [FreeBSD base source revision](https://github.com/freebsd/freebsd-src/tree/3eb35a58c777061124012cd868fda7e47771c022)

### What changes in the DRM package

| Path | Defect in the pinned port | Change |
| --- | --- | --- |
| i915 GGTT | The fbdev hook registered only the console framebuffer interval with FreeBSD VM. Other offsets within the CPU-mappable integrated GPU aperture could lack fictitious page descriptors. | Register the probed CPU-mappable window at device initialization, check it fits the hardware resource, and release the same interval at GGTT teardown. A headless device gets the same coverage. Devices with a separate local-memory or stolen-memory BAR retain their existing handling. |
| i915 GEM CPU mmap | On the legacy ioctl the local error from the VM operation or virtual-memory limit check was discarded, and the ioctl could report success. | Map the existing shmem object through FreeBSD vm_mmap_object and return VM errors to the caller. This affects clients using this ioctl on supported hardware. Modern mmap-offset clients use a different entry point. |
| i915 PRIME dma-buf mmap | The file operation synthesized an incomplete Linux VMA with a byte offset in a page-offset field. The system-shmem callback expected a Linux file mmap method. It could not install the requested mapping in the caller's FreeBSD vm_map. | The i915 system-shmem exporter supplies its backing VM object. The FreeBSD file operation maps it at the requested byte offset with the requested sharing and protection and holds a VM reference. A read-only re-export of a writable buffer gets its own file view. |
| GEM writes and firmware staging | The Linux paths finish copied data with write_end. The FreeBSD paths dropped the page reference immediately after copying through a kernel mapping, without marking the resulting bytes dirty, and omitted the error check for page acquisition. The integrated GuC/HuC firmware loading code calls this initializer. | Mark a page dirty when bytes were written, then release it. Propagate a pager error and release a partially constructed object. This lets FreeBSD VM preserve written data during reclamation. |
| Display frontbuffer teardown | The code looked up the i915 device through the GEM object after clearing the frontbuffer association, a step that can drop the final reference. | Save the device pointer before clearing the association and use it to release the tracking lock. Backport by JustAnotherHumanBeing. |
| i915 display timestamps | The scanout-position callback took its before/after clock samples with LinuxKPI ktime_get(), which uses cached uptime on 15.1. Two reads within one cache interval can report zero elapsed time; a pair straddling a refresh of the cached time can overstate it. | Bracket the scanline register read with native nanouptime() on FreeBSD. DRM uses the elapsed interval to decide whether to retry and uses the ending timestamp to date the vblank event. |

On Alder Lake-P, the firmware initializer is the relevant caller of the dirty-page fix. The driver disables the legacy userspace GEM PWRITE ioctl on graphics generation 12 except Tiger Lake. The PWRITE correction benefits older supported clients. Successful firmware loading in the recorded boot and a defect in how firmware pages survive reclaim can both be true. [i915 firmware staging](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c) · [PWRITE generation check](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/i915_gem.c) · [Linux 6.12.110 shmem writes](https://github.com/gregkh/linux/blob/v6.12.110/drivers/gpu/drm/i915/gem/i915_gem_shmem.c)

The upstream aperture report describes Ivy Bridge. Its reproduction and performance impact have not been established on this Alder Lake machine. PR 534 proposes a broader PCI-wide implementation and requires an additional FreeBSD base change. The release overlay uses the aperture already probed by i915. [Issue 526](https://github.com/freebsd/drm-kmod/issues/526) · [PR 534](https://github.com/freebsd/drm-kmod/pull/534) · [Frontbuffer PR 495](https://github.com/freebsd/drm-kmod/pull/495) · [dma-buf issue 488](https://github.com/freebsd/drm-kmod/issues/488) · [Patches](../patches/drm-612-kmod)

### Build, install and revert

Use a FreeBSD 15.1 amd64 host, git, matching kernel sources in /usr/src/sys, and a ports tree with the pinned DRM tag and Mesa 26.2.2. The reference ports revision is b3d2be46c7dd86b743970d4c3ec4805407556fcb. SYSDIR and PORTSDIR override the default paths. If the machine follows ports main, a second checkout keeps the build reproducible without changing /usr/ports. A full git checkout with the reference commit can create it with the following commands.

```sh
git -C /usr/ports worktree add --detach "$HOME/adl-ports" b3d2be46c7dd86b743970d4c3ec4805407556fcb
export PORTSDIR="$HOME/adl-ports"
```

From this driver repository, run as your desktop user. The scripts use sudo or doas for the final pkg transaction if necessary. Ports may also require privileges to install missing dependencies. On ZFS, a boot environment taken before the install preserves the current kernel and its matching modules for recovery.

```sh
sh tools/build-adl-mesa.sh
sh tools/build-adl-drm.sh --install
```

Restart applications for Mesa. Reboot normally to activate the installed kernel modules. The kernel package replaces the entire matching drm-612-kmod set, including dmabuf, drm, ttm and i915kms. The installer refuses a package transaction that would remove another package. Both installers keep the resulting package archives in the printed build directory. Use the DRM script without --install for a package-only build, or pass --stage-only to the Mesa script for an isolated Mesa build. FreeBSD and Linuxulator share the kernel changes. Linuxulator and 32-bit graphics userspace require Mesa libraries built for those ABIs.

If mesa-devel is also installed, run Stud with the installed stable compiler explicitly.

```sh
sh tools/run-stud-glsl.sh --installed-mesa
```

To restore stock packages as root, run `pkg install -f drm-612-kmod mesa-libs mesa-dri` using the normal configured package repository and reboot. If using a boot environment to roll back, boot the pre-install environment instead.

### Page representation, TTM and synchronization

FreeBSD 15.1 already stores i915 shmem in a native swap-backed vm_object and obtains wired vm_pages through vm_page_grab_valid. The release has a different LinuxKPI page layout than the optional shadow-page design in D58320. Changing that layout in an external KLD would change an ABI shared with the base kernel. The drm-6.12 memory-region selector assigns ordinary integrated system memory to i915_gem_shmem_setup. It selects the TTM system backend for discrete GPUs. An Alder Lake patch that rewrote only the TTM pool would miss these shmem allocations. [Native shmem allocator](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/src/linux_shmemfs.c) · [Region selection](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/intel_memory_region.c) · [D58320](https://reviews.freebsd.org/D58320)

The base LinuxKPI code reverses the bus_dma preparation flags for transfers to and from a device. Bidirectional mappings omit one side of the transfer, and explicit scatter-gather ownership changes have empty implementations. The separate base-source patch corrects both directions, pairs bidirectional pre/post operations, and synchronizes a scatterlist using its existing shared bus-DMA map. Map/unmap still respect DMA_ATTR_SKIP_CPU_SYNC. The i915 GGTT prepare path explicitly passes that flag. This base correction has wider driver coverage and needs testing on DMA hardware, particularly for mappings that bounce. [Base patch](../patches/freebsd-15.1) · [FreeBSD bus_dma(9)](https://man.freebsd.org/cgi/man.cgi?query=bus_dma&sektion=9) · [i915 GGTT DMA flags](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/i915_gem_gtt.c)

The base patches are optional and are installed through the machine's normal custom kernel process. Use a matching 15.1 source checkout and the kernel configuration appropriate to that machine. As a source-tree owner, from this driver repository:

```sh
# For the repeated Vulkan device-mapping leak, apply this patch alone.
patchfile="$PWD/patches/freebsd-15.1/0002-linuxkpi-close-discarded-device-mappings.patch"
git -C /usr/src apply --check -p0 "$patchfile" && git -C /usr/src apply -p0 "$patchfile"
```

Rebuild the kernel and its modules with the same configuration. After installing and booting that kernel, rebuild external LinuxKPI consumers against the same source headers, including the DRM package. The separate streaming DMA patch (0001) changes inline code and adds a symbol. Apply it separately if testing that change. Patch 0002 changes the LinuxKPI implementation without changing its interface. Keep the kernel and its dependent modules together when reverting. On a stock pkgbase system, both package scripts above work without this optional kernel rebuild.

The dma-buf file's poll method now checks reservation fences. A read waits for GPU writers and a write waits for readers and writers. KWin's DRM backend polls the buffer plane descriptors when it has no explicit fence. Previously the FreeBSD file method returned ENOTSUP as the event mask, which could look readable even with a pending write. Ready buffers take an allocation-free path. For pending work the buffer registers a native selector and a fence callback, then wakes waiting threads when the fence signals. The CI-only module exercises the installed file operation with an idle buffer, pending read and write fences, a blocking wakeup, and last close with a pending fence. It is built separately from the distributed kernel package. [KWin framebuffer readiness](https://github.com/KDE/kwin/blob/4a4eb466426249c1a71894e50b285864b0ce8a7e/src/backends/drm/drm_buffer.cpp#L88) · [KWin poll mask](https://github.com/KDE/kwin/blob/4a4eb466426249c1a71894e50b285864b0ce8a7e/src/utils/filedescriptor.cpp#L117)

### Desktop frame delivery on X11 and Wayland

The December 2 log records one unique late display update on pipe A. The vblank counter advanced from 21428 to 21429 while i915 programmed the display. The before/after log snapshots contain the same event. Its presence establishes a past missed update window; its frequency during an interactive session is unknown. The kernel checks the frame counter to report this event. The clock correction improves event timestamp accuracy and leaves the update scheduling and warning in place. [Recorded event](../logs/mt7902-diag-20261202-211001/dmesg-after.txt#L901) · [i915 update deadline check](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/display/intel_crtc.c#L680)

With default settings DRM requests 20 microseconds of precision. The cached uptime API can return the same sample across that entire interval. Using the precise FreeBSD uptime counter retains the clock domain and allows DRM to estimate the uncertainty of the scanout read. This matters for software that uses these kernel timestamps to pace presentation. Physical frame-time and latency measurements require a machine with an active Intel display. The timing change is in drm-612-kmod; a machine with the preceding Mesa build can install it by rebuilding only that kernel package and rebooting. [DRM timestamp calculation](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/drm_vblank.c#L753) · [15.1 LinuxKPI clock implementation](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/include/linux/ktime.h#L194)

### Native system-memory allocation and buffer sharing

On FreeBSD 15.1 amd64, every successful native shmem page lookup wires a 4 KiB page. The old i915 error path decided whether to release any wires by comparing the current scatterlist entry to the first one. A single physical run can cover several pages, so the first entry could still own every page acquired so far. Patch 0008 tracks the actual acquisitions and releases them on page lookup or descriptor allocation failure. It also covers a failure after the first page when DMA requires one descriptor per page. [Native page acquisition](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/src/linux_shmemfs.c) · [i915 patch](../patches/drm-612-kmod/0008-size-native-shmem-scatterlists-by-run.patch)

For ordinary coalescible shmem buffers, the old allocator requested a full scatterlist entry for every page, then allocated a second table to trim it. The patch passes a temporary vector of page pointers to the release's scatterlist builder, which allocates the final table for the physical runs with the device's maximum segment length. Up to 16 pointers fit on the stack. A 64 MiB object has 16,384 pages. The old staging table needed at least 512 KiB of descriptor payload on amd64, before chaining overhead. The new temporary vector needs 128 KiB, plus the final table in both cases when trimming was necessary. With entirely fragmented pages, the old table needed no trim and the new vector adds 128 KiB temporarily. The mandatory one-descriptor-per-page DMA path skips the vector. These are storage calculations. The CPU cost of scanning the vector and the effect on frame times depend on the workload. [15.1 scatterlist implementation](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/include/linux/scatterlist.h)

Patch 0009 balances exporter attach/detach after a failed pin, undoes a successful pin when the subsequent mapping returns NULL, and gives back the reserved file descriptor if sync-file creation fails. Export now allocates its native file before initializing internal synchronization state and destroys the per-buffer locks at final close. The dynamic-pin cases concern exporters that implement the pin callback. i915's own exporter pins through its attach callback. File creation and final close apply to i915 exports too. [dma-buf patch](../patches/drm-612-kmod/0009-unwind-native-dmabuf-allocation-failures.patch) · [FreeBSD file reservation](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/include/linux/file.h)

FreeBSD review D62135 traces a leak with a direct link to Mesa ANV. The i915 device mmap method acquires a GEM reference for each successful mapping. On a duplicate mapping, LinuxKPI reuses a single device-pager object but used to free the new VMA without its driver's close callback. Each such mapping could retain the whole GEM object after the client exits. The 15.1 base patch adapts Emmanuel Vadot's proposed fix. It holds the duplicate's reference through pager acquisition, calls close under the mapping semaphore, and balances a successful driver mmap even if initial pager allocation fails. This patch is outside the ports package. It requires building and booting the matching FreeBSD kernel. The upstream report includes OpenGL ES and Vulkan results. Its tests did not measure Plasma frame times. [D62135 and upstream workload](https://reviews.freebsd.org/D62135) · [FreeBSD 15.1 backport](../patches/freebsd-15.1/0002-linuxkpi-close-discarded-device-mappings.patch)

#### Other reports checked for this release

| Report | Applicability to the recorded ADL-P GT2 |
| --- | --- |
| [#526](https://github.com/freebsd/drm-kmod/issues/526) and [#534](https://github.com/freebsd/drm-kmod/pull/534) | Patch 0002 already registers the GGTT aperture reported by i915. The original issue involved Ivy Bridge. The proposed PCI-wide solution requires coordinated base-kernel work. |
| [#488](https://github.com/freebsd/drm-kmod/issues/488) and [#495](https://github.com/freebsd/drm-kmod/pull/495) | Patches 0003–0004 cover the supported native CPU and PRIME shmem mappings. Patch 0001 already incorporates the frontbuffer lifetime fix. |
| [FreeBSD PR 298279](https://bugs.freebsd.org/bugzilla/show_bug.cgi?id=298279), [#527](https://github.com/freebsd/drm-kmod/issues/527), [#530](https://github.com/freebsd/drm-kmod/pull/530) | The managed-device pager can transfer a real page out of its backing shmem object during CPU mapping. The proposed driver-side restore is guarded for Coffee Lake. Page ownership across mappings and eviction remains an outstanding base-kernel issue for this overlay. Two reviews change how the VM represents such mappings. [D59883](https://reviews.freebsd.org/D59883) · [D59481](https://reviews.freebsd.org/D59481) |
| [D60130](https://reviews.freebsd.org/D60130) and [D59436](https://reviews.freebsd.org/D59436) | i915 can ask for a write-combining CPU mapping. The 15.1 LinuxKPI vmap implementation ignores the requested cache mode. Overlapping aliases of the same physical page have to agree throughout their lifetimes. D60130 proposes tracking those aliases in the base VM. This remains open for 15.1. The affected path is a kernel virtual mapping, and its use during desktop stutter has not been measured. [15.1 vmap](https://github.com/freebsd/freebsd-src/blob/3eb35a58c777061124012cd868fda7e47771c022/sys/compat/linuxkpi/common/src/linux_page.c#L425) · [i915 mapping request](https://github.com/freebsd/drm-kmod/blob/1d054ae55685c45c23aa86541427dfc72afa9ca1/drivers/gpu/drm/i915/gem/i915_gem_pages.c#L306) |
| [#496](https://github.com/freebsd/drm-kmod/pull/496) | The CPU mapping change concerns Meteor Lake stolen memory. Its BAR handling is not evidence of the same fault in Alder Lake-P system shmem. |
| [#480](https://github.com/freebsd/drm-kmod/issues/480) | An Alder Lake-N user reports mpv hanging with Vulkan. The report does not establish a memory fault on ADL-P or a fix for the client's GLSL compilation errors. |

### Verify the change on hardware

The package jobs run on FreeBSD 15.1 amd64 virtual machines. The PRIME program exercises a real i915 render node after the updated modules have booted. It creates a two-page GPU buffer, exports it read-write and read-only, writes two distinct values, then reads the second page through a nonzero-offset mapping after closing the GEM handle and writer fd.

```sh
cc -std=gnu11 -Wall -Wextra -Werror -I/usr/local/include/libdrm tests/i915_shmem_prime.c -o /tmp/i915-prime
/tmp/i915-prime /dev/dri/renderD128
```

For frame pacing, use the same scene, renderer, resolution, power profile and shader compatibility setting. Record frame times over the same interval after a warm-up. Compare median and 99th-percentile frame times and the number of frames over 33.3 ms. Compare stock and patched DRM with Mesa held fixed, then compare Mesa with DRM held fixed. Record a separate cold-cache run for shader compilation. This distinguishes a change in sustained frame delivery from a change in first-launch compilation. A native package build and the PRIME check do not measure gaming performance.
