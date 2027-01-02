# DRM-NATIVE r042 for FreeBSD 15.2 amd64

This snapshot was checked against the running GamerPC installation. The graphics archive contains all five replacement graphics modules, linker hints, postboot probes, loader settings and a guarded upgrade from the exact r040 installation. The other 872 kernel set files are common to that base. This is a graphics upgrade, not a standalone boot image. Do not mix modules with an arbitrary kernel.

The native archive contains the cumulative patch from the r035 tree in this repository, the incremental r041 patch, manifests, build scripts and validation records. The upstream base is 6.12.110_3 with selected backports. The five modules have zero linked LinuxKPI imports. Full Linux 7.4 parity remains under development.

## Reconstruct the driver source

Run from this directory in a fresh clone. Use a new directory so an existing source tree stays intact.

```sh
set -eu
sha256 graphics.tar.xz native.tar.xz | cmp SHA256 -
mkdir work
cd work
tar -xf ../native.tar.xz
tar -xf ../graphics.tar.xz
cp -R ../../source ./source
(cd source && GIT_CEILING_DIRECTORIES="$(dirname "$PWD")" git apply --whitespace=error ../r035-to-r042.patch)
python3 - <<'PY'
from pathlib import Path
import hashlib
for line in Path('SHA256.source').read_text().splitlines():
    digest, filename = line.split('  ', 1)
    if hashlib.sha256((Path('source') / filename).read_bytes()).hexdigest() != digest:
        raise SystemExit(filename)
print("r042 sources verified")
PY
```

Read INSTALL.md and permanent/install.sh before any installation. The installer checks the original loader files and kernel hashes and requires existing r035 and r040 recovery sets. For a rebuild use a separate extraction of native.tar.xz and the same source reconstruction. Run `SYSDIR=/path/to/matched/freebsd-src/sys sh compile.sh` there. The development validation scripts additionally reference historical trees, guest images and pinned upstream sources on the original build machine.
