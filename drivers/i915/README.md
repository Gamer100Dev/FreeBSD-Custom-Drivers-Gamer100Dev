# Intel i915 — DRM-NATIVE r023

Experimental FreeBSD 15.2-RELEASE amd64 graphics stack, version `6.12.110_3+fb-native.r023`. The reference machine uses an Intel Core i3-1215U with Alder Lake-P graphics (8086:46b3, revision 0x0c) and a 1920×1080 display. The owner reported 60 FPS in Roblox with ACPI and precise scanout timing enabled. No controlled gaming comparison isolates the effect of those settings.

## Contents and provenance

- [source](source) contains the four-module build snapshot derived from [FreeBSD drm-kmod](https://github.com/freebsd/drm-kmod/tree/eac2cf46614e915c6dfed9d0c26dc0c10800772d), including Linux-derived graphics code and FreeBSD adaptations. Preserve each file's license and copyright notices. The repository's root license does not supersede them.
- [freebsd-15.2.patch](freebsd-15.2.patch) is cumulative against FreeBSD src commit `188a89823921121b43c933fdee8060a1775d8dab`. It includes changes to LinuxKPI, locking and backlight support. Do not layer it on top of the older 15.1 overlay.
- [SHA256.sources](SHA256.sources) covers the 1,075 snapshot files. [SHA256.reference](SHA256.reference) identifies the tested binaries. Local paths, build dates and compiler versions can change binary hashes.
- The stack still requires FreeBSD LinuxKPI and LinuxKPI Video. The reference build imported 84 distinct symbols from those providers. Retain the matching kernel modules.

## Build on FreeBSD

Start with a separate clean FreeBSD source checkout at the pinned revision. Run these commands from this directory. The kernel build needs the matching FreeBSD build environment and sufficient object storage.

```sh
src=/path/to/freebsd-src
git -C "$src" rev-parse HEAD
git -C "$src" apply --check "$PWD/freebsd-15.2.patch"
git -C "$src" apply "$PWD/freebsd-15.2.patch"
make -C "$src" -j4 buildkernel KERNCONF=GENERIC
SYSDIR="$src/sys" JOBS=4 sh build.sh
```

The script verifies the source manifest and builds without installing. It prints paths and checksums for dmabuf.ko, ttm.ko, drm.ko and i915kms.ko. Use the same patched source and toolchain for kernel and modules. Keep a working recovery kernel. Stage GENERIC and its modules in a fresh isolated directory, add all four matching graphics modules and firmware, then regenerate linker hints with `kldxref`. Avoid mixing stock and custom modules. Never replace a running driver in place.

The reference uses firmware from the FreeBSD gpu-firmware-intel-kmod-alderlake and gpu-firmware-intel-kmod-tigerlake packages. Required images for this GPU are i915/adlp_guc_70.bin, i915/tgl_huc.bin and i915/adlp_dmc.bin. See [firmware sources and license](https://github.com/freebsd/drm-kmod-firmware/tree/2c12915d69954673c782a9a55c6ec39c19cfea93). Firmware and prebuilt kernels are excluded.

## Reference configuration

Use these settings only for a one-time test after verifying a separate installation. The timecounter selection affects the whole system. Check that ACPI is supported with positive quality first. Leave any existing nextboot selection intact.

```sh
sysctl kern.timecounter.choice kern.timecounter.tc.ACPI.quality
sudo nextboot -k kernel.drmnative-r023 \
  -e hw.i915kms.enable_guc=3 \
  -e hw.dri.i915_guc_irq_tq=1 \
  -e kern.timecounter.hardware=ACPI \
  -e hw.dri.i915_precise_vblank=1
```

After a manual reboot, check the loaded kernel, module paths, firmware and controls.

```sh
sysctl kern.bootfile kern.timecounter.hardware hw.dri.i915_precise_vblank
sysctl hw.dri.i915_custom_build hw.dri.i915_firmware
sysctl hw.dri.drm_vblank_broadcast hw.dri.drm_syncobj_absolute
kldstat -v
```

The reference machine used GuC submission, SLPC and authenticated HuC. A one-time boot leaves the previous default available for recovery. If startup fails, select your known working kernel in the FreeBSD loader.

## Validation scope

On the original HPET boot with precise scanout disabled, all 144 concurrent vblank replies hit their requested sequences. The prior build hit 17 of 144. Median expired binary syncobj wait fell from 1.79 ms to 0.045 ms. Concurrent waits, invalid input handling, PRIME sharing, GEM mapping lifetimes, context cleanup and sync descriptors passed the hardware suite. Those tests do not establish game performance. Suspend, power-off and other GPU models require separate validation.
