#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Pack a Linux build (tools/build/build-linux.sh) into openMERC-<version>-linux-<arch>.tar.gz + .sha256.
# The archive holds openMerc, openMerc-ded, openMERC.sh, the renderer and sound modules and the folder openmerc/
# (game and player modules, zz_openmerc.pak, om_materials.pak, bundled libraries, licences). It is unpacked into the Soldier of
# Fortune folder (next to base/) or a folder inside it and adds no file the game has (docs/impl/INSTALL-LAYOUT.md).
#
# usage: tools/build/package-linux.sh [build root] [out dir]
# env:   OM_SDL3_LIB    libSDL3.so.0 to bundle (default: the system one; best an SDL build that loads its
#                       X11/Wayland/audio back ends at run time)
#        OM_OPENAL_LIB  libopenal.so.1 to bundle (default: the system one)
#        OM_NO_BUNDLE=1 bundle neither; the system libraries are used
set -euo pipefail

REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
OUT=${1:-$REPO/build-linux-x86_64-Release}
DEST=${2:-$OUT}
REL=$OUT/release
[ -x "$REL/openMerc" ] || { echo "no build in $REL (run tools/build/build-linux.sh)" >&2; exit 1; }

VER=$(sed -n 's/^#define OM_VERSION "\(.*\)"/\1/p' "$REPO/engine/src/common/header/om_version.h")
case "$(LC_ALL=C readelf -h "$REL/openMerc" | sed -n 's/^ *Machine: *//p')" in
  *X86-64*) ARCH=x86_64 ;;
  *80386*)  ARCH=i386 ;;
  *AArch64*) ARCH=arm64 ;;
  *) echo "unknown architecture of $REL/openMerc" >&2; exit 1 ;;
esac
NAME=openMERC-$VER-linux-$ARCH

find_lib() { # <soname>: path of the system library
  "$(command -v ldconfig || echo /sbin/ldconfig)" -p | awk -v n="$1" -v a="$ARCH" '$1 == n && (a == "i386" ? $0 !~ /x86-64|AArch64/ : a == "arm64" ? $0 ~ /AArch64/ : $0 ~ /x86-64/) { print $NF; exit }'
}

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
P=$STAGE
D=$P/openmerc
mkdir -p "$D"
cp "$REL/openMerc" "$REL/openMerc-ded" "$REL/OMsnd.so" "$REL/omlight" "$P/"
for r in ref_gl3.so ref_gles3.so; do [ -f "$REL/$r" ] && cp "$REL/$r" "$P/"; done
cp "$REL/base/gamex86.so" "$REL/base/player.so" "$REL/base/zz_openmerc.pak" "$D/"
if [ -f "$REL/base/om_materials.pak" ]; then cp "$REL/base/om_materials.pak" "$D/"; fi
cp "$REPO/LICENSE" "$REPO/THIRD_PARTY.md" "$D/"
mkdir -p "$D/licenses"
cp "$REPO"/licenses/*.txt "$D/licenses/"
cp "$REPO/dist/README-linux.txt" "$D/README.txt"
mkdir -p "$D/hd"
cp "$REPO/dist/README-hd.txt" "$D/hd/README.txt"
install -m 755 "$REPO/dist/openMERC.sh" "$P/openMERC.sh"
strip --strip-unneeded "$P/openMerc" "$P/openMerc-ded" "$P/omlight" "$P"/*.so "$D"/*.so

if [ "${OM_NO_BUNDLE:-0}" != "1" ]; then
  mkdir -p "$D/lib"
  sdl=${OM_SDL3_LIB:-$(find_lib libSDL3.so.0)}
  oal=${OM_OPENAL_LIB:-$(find_lib libopenal.so.1)}
  [ -f "$sdl" ] && [ -f "$oal" ] || { echo "libSDL3.so.0 or libopenal.so.1 not found" >&2; exit 1; }
  cp -L "$sdl" "$D/lib/libSDL3.so.0"
  cp -L "$oal" "$D/lib/libopenal.so.1"
  # omlight's OpenMP runtime (GCC): not every desktop has libgomp installed
  if readelf -d "$P/omlight" | grep -q 'libgomp.so.1'; then
    gomp=${OM_GOMP_LIB:-$(find_lib libgomp.so.1)}
    [ -f "$gomp" ] || { echo "libgomp.so.1 not found (OM_GOMP_LIB)" >&2; exit 1; }
    cp -L "$gomp" "$D/lib/libgomp.so.1"
    gpl3=${OM_GPL3_TEXT:-/usr/share/common-licenses/GPL-3}
    [ -f "$gpl3" ] || { echo "GPL-3 text not found (OM_GPL3_TEXT)" >&2; exit 1; }
    cp "$gpl3" "$D/lib/GPL-3.0.txt"
    cat > "$D/lib/LICENSE-libgomp.txt" <<'TXT'
libgomp.so.1: the GNU Offloading and Multi Processing Runtime Library of GCC, https://gcc.gnu.org
(OpenMP runtime of omlight, the lightmap re-bake). Unmodified build of the distribution the package was
made on; its source code is in that distribution's gcc package and at https://gcc.gnu.org.

Copyright (C) Free Software Foundation, Inc. GPL version 3 or later (GPL-3.0.txt next to this file) with the
GCC Runtime Library Exception version 3.1 (https://www.gnu.org/licenses/gcc-exception-3.1.html). It is a
separate shared library: replace lib/libgomp.so.1 with any compatible build, or delete it to use the system one.
TXT
  fi
  strip --strip-unneeded "$D"/lib/*.so.*
  cat > "$D/lib/LICENSE-SDL3.txt" <<'TXT'
libSDL3.so.0: Simple DirectMedia Layer 3, https://github.com/libsdl-org/SDL

Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
TXT
  cat > "$D/lib/LICENSE-OpenAL-Soft.txt" <<'TXT'
libopenal.so.1: OpenAL Soft, https://github.com/kcat/openal-soft
Copyright (C) Chris Robinson and the OpenAL Soft contributors.

OpenAL Soft is free software under the GNU Library General Public License,
version 2 or (at your option) any later version (LGPL-2.0.txt next to this
file, also https://www.gnu.org/licenses/old-licenses/lgpl-2.0.txt). The source code of
this unmodified library is at https://github.com/kcat/openal-soft (also in the
openal-soft package of your distribution). It is a separate shared library:
replace lib/libopenal.so.1 with any compatible build, or delete it to use the
system one.
TXT
  lgpl=${OM_LGPL_TEXT:-/usr/share/common-licenses/LGPL-2}
  [ -f "$lgpl" ] || { echo "LGPL-2 text not found (OM_LGPL_TEXT)" >&2; exit 1; }
  cp "$lgpl" "$D/lib/LGPL-2.0.txt"
fi

mkdir -p "$DEST"
DEST=$(cd "$DEST" && pwd)
(cd "$STAGE" && tar --owner=0 --group=0 --numeric-owner --sort=name -czf "$DEST/$NAME.tar.gz" -- *)
(cd "$DEST" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")
echo "Packed $DEST/$NAME.tar.gz"
cat "$DEST/$NAME.tar.gz.sha256"
