# CMake build frontend for native RTL8822BU module

CMake is a build frontend/orchestrator; the module itself is compiled by the
FreeBSD kernel-module make system (bsd.kmod.mk), not by a generic C compiler.
Run this on FreeBSD with a matching source tree and CMake installed.

```sh
cmake -S . -B build -DFREEBSD_SRCROOT=/usr/src
cmake --build build
```

CMake produces `if_rtw88_native.ko`, `if_mt7902_native.ko`,
`ng_ubt_mt7902.ko` and `ps3joy.ko` in the build directory.

To install through CMake's install target:

```sh
cmake --install build --prefix /usr/local
```

That installs the module file into `/usr/local/lib`. Installation and loading
are intentionally not performed automatically by the build. Only load the
module on a test system, and note that this driver is still experimental.
