# Alder Lake graphics on FreeBSD

The recorded machine has an Intel Alder Lake-P GT2, PCI ID `8086:46b3`. Its December 2 boot log shows DMC 2.20 loaded, GuC 70.49.4 with submission and SLPC enabled, and HuC 7.9.3 authenticated. i915 selects the Tiger Lake HuC image for Alder Lake-P. The `tgl_huc.bin` name is expected. These messages establish the firmware state on that boot. [Machine log](../logs/mt7902-diag-20261202-211001/dmesg-after.txt#L178) · [i915 firmware selection](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c#L113)

## What the patches fix

* **ANV Vulkan on i915.** In Mesa 26.2.2 a nested `getparam` passed the success flag from a context-isolation query as the next parameter number. On success that queried parameter 1, the obsolete `I915_PARAM_IRQ_ACTIVE`. The FreeBSD i915 driver rejects it. Mesa consequently overlooked support for a per-context frequency hint that the kernel exposes when GuC submission is active. The first patch queries `I915_PARAM_HAS_CONTEXT_FREQ_HINT` (59) and respects the kernel result. ANV requests the hint only when the application configuration enables `force_guc_low_latency`. Setting it requests more aggressive frequency scaling and can increase power use. Mesa-devel at `66e82ef1f61` already contains the corrected probe. [Kernel query handler](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/i915_getparam.c#L165)
* **Iris OpenGL on i915.** Iris retrieved the kernel's GPU virtual-address-space handle, then passed a boolean to `I915_CONTEXT_PARAM_VM`. This substituted handle 1 for every enabled VM. The kernel allocates handles per open DRM file, and another handle can already occupy slot 1. The second patch passes the actual handle during engine-context creation and uses that same handle in the legacy context path. Kernels without VM control keep the default address space. The same defect is present in the reported development revision. [Kernel handle allocation](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/gem/i915_gem_context.c#L1879)

The ANV change can affect workloads that request the hint. The Iris change matters when the acquired handle differs from 1. Neither condition has been established for the reported slow scene. The native `vkpeak` results already demonstrate GPU execution of the tested FP32 shaders. Hardware compute on this GPU can use the render engine.

## Build the native drivers privately

Use an amd64 FreeBSD ports tree containing Mesa 26.2.2, with the usual dependencies for `graphics/mesa-libs` and `graphics/mesa-dri`. The CI recipe pins the ports tree to `b3d2be46c7dd86b743970d4c3ec4805407556fcb`. Set `PORTSDIR` if yours is outside `/usr/ports`. Run from the repository root.

```sh
sh tools/build-adl-mesa.sh
```

The versioned Mesa source is in the `vendor/mesa` submodule. The build uses the FreeBSD ports' checksummed release archive, applies their normal patches, verifies the two affected source files against the upstream git objects, and stages the local patches in fresh work directories. Both ports are needed because the native Iris implementation ships in the Gallium library owned by `mesa-libs`. The script stages the drivers without installing them. Ports may install missing build dependencies through their normal dependency mechanism.

Use the build directory printed by the script in the commands below. The private launcher selects the staged Intel ICD and Mesa libraries for one native process. The stable control in these examples uses the installed 26.2.2 packages on a system where mesa-devel is normally selected by libmap.

```sh
build="$HOME/mesa-adl-builds/26.2.2.XXXXXXXX"  # substitute the printed directory
env LD_LIBMAP_DISABLE=1 glxinfo -B
sh tools/run-adl-mesa.sh "$build" glxinfo -B
env LD_LIBMAP_DISABLE=1 force_guc_low_latency=true vkpeak 0 fp32-scalar,fp32-vec4,copy-d2d
sh tools/run-adl-mesa.sh "$build" env force_guc_low_latency=true vkpeak 0 fp32-scalar,fp32-vec4,copy-d2d
sh tools/run-adl-mesa.sh "$build" /home/gamer/Stud/build-freebsd/ui/stud-ui
```

Verify the renderer is Intel on both runs. While the client is running, use `procstat -v PID` on the process that owns the graphics context. Look for the printed build directory in its `libgallium-26.2.2.so` or `libvulkan_intel.so` mapping. A matching version banner alone cannot distinguish the two builds. Compare the same scene and power profile with warm caches, alternating control and candidate. Record frame times as well as FPS. Run both Vulkan builds with the hint unset as a separate control. Launch normally to return to the installed drivers. Linuxulator clients and 32-bit clients require Mesa built for their own ABI.

For the exact `graphics/mesa-devel` port at FreeBSD ports commit `6bea69442e0eedc78c9f6d8dff02813dc91a2767`, only the Iris patch is needed. From the driver repository, with `PORTSDIR` set to that ports checkout, stage it in a fresh directory:

```sh
work=$(mktemp -d)
make -C "$PORTSDIR/graphics/mesa-devel" BATCH=yes WRKDIRPREFIX="$work" \
    EXTRA_PATCHES="$PWD/patches/mesa/0002-iris-i915-global-vm.patch" stage
```

## The Roblox shader failures

Mesa emits the reported operand-conversion diagnostic in the GLSL front end, before submitting the shader to the GPU. The diagnostic alone does not establish whether the source is invalid for its declared language version or whether Mesa mishandled a legal conversion. For a Rosemary build that includes its shader dump hook, capture the original and rewritten inputs during the failing launch:

```sh
dump=$(mktemp -d)
echo "$dump"
env ROSEMARY_DUMP_SHADERS="$dump" /home/gamer/Stud/build-freebsd/ui/stud-ui
```

Keep the failing vertex shader's `#version`, extension directives, declarations and operands around reported lines 94–97. A driver change for that failure needs a reproducible GLSL input and the actual GL context profile. A firmware or clock change cannot make a rejected arithmetic expression compile.
