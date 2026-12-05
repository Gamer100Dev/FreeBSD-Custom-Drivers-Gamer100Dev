# Building the native drivers

From the repository root on FreeBSD, point SRCROOT at sources matching the
running kernel. If you have a custom kernel build directory, also export
KERNBUILDDIR with its absolute path.

```sh
SRCROOT=/usr/src sh tools/build-native-module.sh
ls -lh build-native/*.ko
```

The helper builds in a temporary directory, reads the kernel sources and
places the four modules in `build-native/`. Set OUTDIR to choose another
destination. Installation is a separate step. See [the validation
guide](DRIVER-VALIDATION.md) before replacing an active Wi-Fi module.
