# Alder Lake graphics on FreeBSD

The recorded machine has an Intel Alder Lake-P GT2, PCI ID `8086:46b3`. Its December 2 boot log shows DMC 2.20 loaded, GuC 70.49.4 with submission and SLPC enabled, and HuC 7.9.3 authenticated. i915 selects the Tiger Lake HuC image for Alder Lake-P. The `tgl_huc.bin` name is expected. These messages establish the firmware state on that boot. [Machine log](../logs/mt7902-diag-20261202-211001/dmesg-after.txt#L178) · [i915 firmware selection](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c#L113)

## What the patches fix

* **ANV Vulkan on i915.** In Mesa 26.2.2 a nested `getparam` passed the success flag from a context-isolation query as the next parameter number. On success that queried parameter 1, the obsolete `I915_PARAM_IRQ_ACTIVE`. The FreeBSD i915 driver rejects it. Mesa consequently overlooked support for a per-context frequency hint that the kernel exposes when GuC submission is active. The first patch queries `I915_PARAM_HAS_CONTEXT_FREQ_HINT` (59) and respects the kernel result. ANV requests the hint only when the application configuration enables `force_guc_low_latency`. Setting it requests more aggressive frequency scaling and can increase power use. Mesa-devel at `66e82ef1f61` already contains the corrected probe. [Kernel query handler](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/i915_getparam.c#L165)
* **Iris OpenGL on i915.** Iris retrieved the kernel's GPU virtual-address-space handle, then passed a boolean to `I915_CONTEXT_PARAM_VM`. This substituted handle 1 for every enabled VM. The kernel allocates handles per open DRM file, and another handle can already occupy slot 1. The second patch passes the actual handle during engine-context creation and uses that same handle in the legacy context path. Kernels without VM control keep the default address space. The same defect is present in the reported development revision. [Kernel handle allocation](https://github.com/freebsd/drm-kmod/blob/5a12132886cc17b8180532b0dcc94ca64694a8b7/drivers/gpu/drm/i915/gem/i915_gem_context.c#L1879)

The ANV change can affect workloads that request the hint. The Iris change matters when the acquired handle differs from 1. Neither condition has been established for the reported slow scene. The native `vkpeak` results already demonstrate GPU execution of the tested FP32 shaders. Hardware compute on this GPU can use the render engine.

In `vkpeak` 20260527, the FP64 benchmark explicitly returns zero if the device does not advertise `shaderFloat64`. The cooperative-matrix benchmark likewise returns zero when its required capability is absent. Those branches skip the workload. On your two native ANV builds, scalar FP32 increased from 716.84 to 944.52 GFLOPS going from stable to devel, while FP32 vec4 decreased from 981.83 to 678.52 GFLOPS and device copy stayed near 13.7 GB/s. That comparison shows a workload-dependent difference between builds. Establishing a frame-rate difference requires timing the application itself. [vkpeak feature checks](https://github.com/nihui/vkpeak/blob/f108eb11d467eb3d5cdd472f8e080818a117a752/vkpeak.cpp#L1500)

## Build and install the native drivers

Use an amd64 FreeBSD ports tree containing Mesa 26.2.2, with the usual dependencies for `graphics/mesa-libs` and `graphics/mesa-dri`. The CI recipe pins the ports tree to `b3d2be46c7dd86b743970d4c3ec4805407556fcb`. Set `PORTSDIR` if yours is outside `/usr/ports`. Run from the repository root.

```sh
sh tools/build-adl-mesa.sh
```

The versioned Mesa source is in the `vendor/mesa` submodule. The build uses the FreeBSD ports' checksummed release archive, applies their normal patches, verifies the affected source files against the upstream git objects, and applies the local patches in fresh work directories. Both ports are needed because the native Iris implementation ships in the Gallium library owned by `mesa-libs`. By default the script builds both package archives, checks their contents, and asks pkg to install them together. Run the build as your usual user. The final package install uses sudo or doas when needed. A co-installed mesa-devel can retain its libmap preference. Launch Stud with `sh tools/run-stud-glsl.sh --installed-mesa` to select the installed patched stable libraries. Restart applications after installation. Future stock package updates can replace this build.

For a private build or a comparison against stock, use `sh tools/build-adl-mesa.sh --stage-only` before replacing the stock packages. To return to the repository packages, run `pkg install -f mesa-libs mesa-dri` as root using your usual package repository. Downloaded distfiles are cached under the build base. Set `DISTDIR` to reuse an existing writable cache. Ports may install missing build dependencies through their normal dependency mechanism.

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

For the exact `graphics/mesa-devel` port at FreeBSD ports commit `6bea69442e0eedc78c9f6d8dff02813dc91a2767`, the GuC correction is already present. Both the Iris fix and the optional GLSL compatibility patch apply. From the driver repository, with `PORTSDIR` set to that ports checkout, stage it in a fresh directory:

```sh
work=$(mktemp -d)
make -C "$PORTSDIR/graphics/mesa-devel" BATCH=yes WRKDIRPREFIX="$work" \
    EXTRA_PATCHES="$PWD/patches/mesa/0002-iris-i915-global-vm.patch $PWD/patches/mesa/0003-glsl150-uint-literal-compatibility.patch" stage
```

## The Roblox shader failures

The Stud capture includes 272 distinct vertex sources submitted to Mesa. All declare desktop GLSL 1.50. Replaying them with a surfaceless core OpenGL context on Linux Mesa 25.0.7 (llvmpipe) reproduced the arithmetic diagnostics in 25. The other 247 compiled. The failing shaders generate uniform-buffer array indices of the form `(unsigned_expression) * 1 + 0`. The two unsuffixed literals are signed integers. GLSL 1.50 requires compatible operand types here. The captured files do not enable an extension for implicit signed-to-unsigned conversion. The same 272 unmodified inputs all compiled under Mesa's existing `force_glsl_version=400` setting. The OpenGL front end performs this check before the shader reaches Iris or the GPU. [Mesa conversion rules](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.2/src/compiler/glsl/glsl_parser_extras.h) · [Khronos GLSL specifications](https://registry.khronos.org/OpenGL/index_gl.php#specs)

To try the result immediately with your installed Mesa, close Stud and its client, then run this as your desktop user:

```sh
sh tools/run-stud-glsl.sh
```

The launcher runs `/home/gamer/Stud/build-freebsd/ui/stud-ui`, passes through its arguments, sets the option for that process and its children, and uses a separate shader cache. Set `STUD_UI` to select another executable. The option changes the effective language version for other OpenGL shaders in this process too. Launch Stud normally to restore its original compiler settings. A producer-side repair is to emit the unsigned stride and offset as `1u` and `0u`, or emit the index expression directly for identity stride and zero offset.

For the patched Mesa 26.2.2 build, a narrower compatibility option keeps the declared GLSL version. The option permits a nonnegative signed integer literal on either side of addition or multiplication with a scalar `uint` in desktop GLSL 1.50. It is off by default. A freshly built Mesa 26.2.2 on Linux (softpipe) reproduced 25 failures with the option off and compiled all 272 unmodified inputs with it on. The compiler checks operand types, independently of shader names or hashes. To launch the staged build with that option:

```sh
sh tools/run-stud-glsl.sh --patched-mesa "$build"
```

For a matched performance comparison of the driver changes, use the broader stock shader setting on both native stable Mesa builds:

```sh
env LD_LIBMAP_DISABLE=1 sh tools/run-stud-glsl.sh
sh tools/run-adl-mesa.sh "$build" sh tools/run-stud-glsl.sh
```

For an independent regression check with the staged libraries, the following program compiles 14 synthetic shaders twice. It covers both operand orders, strict rejection on other GLSL versions, and signed variables, negative values, vectors and other operators. It returns zero if all expected compile statuses match. It requires EGL development headers and a surfaceless desktop GL 3.3 context.

```sh
cc -std=c99 -I/usr/local/include tests/mesa_glsl_uint_literals.c -L/usr/local/lib -lEGL -o "$build/test-uint-literals"
sh tools/run-adl-mesa.sh "$build" env MESA_SHADER_CACHE_DISABLE=true allow_glsl_150_uint_literals=false "$build/test-uint-literals" off
sh tools/run-adl-mesa.sh "$build" env MESA_SHADER_CACHE_DISABLE=true allow_glsl_150_uint_literals=true "$build/test-uint-literals" on
```

The replay measures vertex compilation. It does not exercise program linking, fragment-uniform reflection, Vulkan, or frame presentation. The separate `HeightmapDebugPS` uniform-parser error still needs a matched fragment source and the client's reflection log.
