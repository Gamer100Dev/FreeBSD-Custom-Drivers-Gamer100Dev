# Intel i915 DRM-NATIVE r035

Experimental FreeBSD 15.2-RELEASE amd64 build for Intel Alder Lake-P graphics (reference device 8086:46b3). The FreeBSD-only build uses FreeBSD LinuxKPI and Linux-derived code from [drm-kmod](https://github.com/freebsd/drm-kmod/tree/eac2cf46614e915c6dfed9d0c26dc0c10800772d). Preserve the individual licenses and notices.

## Fresh installation

Keep a working stock kernel, a backup and local console access. Review the pinned source revision for security updates before deploying. Allow space for a full FreeBSD source tree, toolchain, kernel objects and staging. Start as an ordinary user with Git and sudo or doas. Use a trusted checkout in a private directory.

```sh
git clone https://github.com/Gamer100Dev/FreeBSD-Custom-Drivers-Gamer100Dev.git
cd FreeBSD-Custom-Drivers-Gamer100Dev
JOBS=4 sh tools/freebsd-stack.sh all
```

The script installs build and runtime dependencies with pkg. To review the output before system installation, run the phases separately from the repository root.

```sh
sh tools/freebsd-stack.sh deps
sh tools/freebsd-stack.sh prepare
sh tools/freebsd-stack.sh build
sh tools/freebsd-stack.sh check
sudo sh tools/freebsd-stack.sh install
```

Preparation fetches FreeBSD commit 188a89823921121b43c933fdee8060a1775d8dab into .stack-build/src. It verifies SHA256.sources, applies freebsd-15.2.patch and installs the r035 provider and memory reclamation sources. Use a fresh absolute WORKDIR for another build and pass it to every phase. SHA256.reference records the original machine's binaries. Local toolchains and build paths can change the hashes.

The installer stages GENERIC, dmabuf, ttm, drm, i915kms, linuxkpi, linuxkpi_video, lindebugfs, Intel firmware and if_mt7902_native in /boot/kernel.drmnative-r035. It installs MediaTek firmware, mt7902bt, a disabled Wi-Fi startup script and two local packages. Existing r035 directories or suite packages block installation. Installation spans multiple filesystems and can partially complete on error.

## Trial boot and activation

Review loader settings for explicit paths to other DRM modules. Avoid mixing builds. From a local console schedule a single trial boot with `sudo nextboot -k kernel.drmnative-r035`. Reboot manually when ready. Check `sysctl kern.bootfile` before loading anything. If i915kms is absent from `kldstat`, run `sudo kldload i915kms`. Check dmesg for firmware errors before starting Plasma.

- Follow [Desktop Essentials](../../freebsd-desktop-essentials/README.md) to enable D-Bus, check for competing power managers, and start fbsdprofiles and aquanetd. Run `fbsd-powerctl doctor` as the Plasma user.
- On MT7902 machines follow [Wi-Fi setup](../../docs/NATIVE-MT7902-AUTOSTART.md) using the already installed module and rc script. Enable mt7902_native explicitly. Configure WPA locally before switching connections.
- Follow [Bluetooth setup](../../docs/mt7902-bluetooth.md) after verifying the USB device. AquaBlue provides classic Bluetooth discovery only. Pairing is separate.

## Recovery

Cancel a pending trial with `sudo nextboot -D`. Select the stock kernel in the loader if necessary. Restore previous rc.conf and loader settings and follow the suite uninstall instructions. Remove the added helper, startup script and optional Bluetooth hook only if installed by this procedure. Keep shared firmware. After confirming the stock kernel with `sysctl kern.bootfile`, the separate r035 boot directory can be archived or removed.
