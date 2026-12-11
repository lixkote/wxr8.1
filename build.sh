#!/usr/bin/env bash
# build.sh - Linux cross-build of WXR (same targets and out\ layout as build.ps1), with the distro's MinGW-w64.
# Usage: ./build.sh [target ...]   targets: layer launcher broker dcomp rtstub wxrpkg wxrsetup msa tools installer package
#        (default: layer launcher broker dcomp rtstub wxrpkg wxrsetup msa tools), plus "retail" = no logging.
# Needs: x86_64-w64-mingw32-gcc(-posix), python3 + dnfile, deps/winmd (*.winmd, for rtstub), wimlib.h (libwim-dev),
#        deps/toolchain/wimlib/bin/libwim-15.dll (copied next to wxrsetup.exe), mono (xbuild/mcs) for the installer.
set -euo pipefail
W="$(cd "$(dirname "$0")" && pwd)"; src="$W/src"; out="$W/out"; deps="$W/deps"
VERSION="0.4.0-w81"
CC="${CC:-x86_64-w64-mingw32-gcc-posix}"; command -v "$CC" >/dev/null || CC=x86_64-w64-mingw32-gcc
NM=x86_64-w64-mingw32-nm; DLLTOOL=x86_64-w64-mingw32-dlltool
WIMINC="${WIMINC:-$deps/toolchain/wimlib/bin/devel}"; [ -f "$WIMINC/wimlib.h" ] || WIMINC=/usr/include
targets=("$@"); [ ${#targets[@]} -eq 0 ] && targets=(layer launcher broker dcomp rtstub wxrpkg wxrsetup msa tools)
RETAIL=()
if printf '%s\n' "${targets[@]}" | grep -qx retail; then
  RETAIL=(-DWXR_RETAIL); mapfile -t targets < <(printf '%s\n' "${targets[@]}" | grep -vx retail)
  [ ${#targets[@]} -eq 0 ] && targets=(layer launcher broker dcomp rtstub wxrpkg wxrsetup msa tools); echo 'retail build: no logging'
fi
has() { printf '%s\n' "${targets[@]}" | grep -qx "$1"; }
run() { echo "gcc $*"; "$CC" -D_WIN32_WINNT=0x0601 -include "$W/tools/compat/msvcrt_wcstok.h" "$@"; }
mkdir -p "$out"

if has layer; then
  mkdir -p "$out/sysdll"
  run -shared -O2 -w "${RETAIL[@]}" -o "$out/sysdll/wxrsys.dll" "$src/layer/wxrsys.c" "$src/layer/wxrsys.def" \
      -lkernel32 -lole32 -loleaut32 -lgdi32 -luser32 -lcomctl32 -luuid -static-libgcc
fi
if has launcher; then
  run -O2 -static -w -o "$out/wxrrun.exe" "$src/launcher/wxrrun.c"
  run -O2 -static -w -mwindows -o "$out/wxr.exe" "$src/launcher/wxr.c" -lole32 -luuid -lshell32
  run -O2 -static -Wall -municode -o "$out/wxruninstall.exe" "$src/launcher/wxruninstall.c" -lpsapi
fi
if has broker; then
  run -O2 -w "${RETAIL[@]}" -o "$out/wxrsvc.exe" "$src/broker/wxrsvc.c" -ldbghelp -static
fi
if has dcomp; then
  c="$src/dcomp"; o="$W/obj/dcomp"; mkdir -p "$o" "$out/dcomp"
  ( cd "$c"
    python3 -I tools/gen_dcomp_tables.py gen >/dev/null
    $DLLTOOL -d src/winrt_string.def -l "$o/libwinrt_string_api.a"
    FL=(-O2 -w -D_WIN32_WINNT=0x0601 -DDCOMP_BUILD -Igen -Isrc "${RETAIL[@]}")
    rm -f "$o"/*.o
    "$CC" "${FL[@]}" -DDllGetActivationFactory=comp_engine_GetFactory -c src/comp_core.c -o "$o/comp_core.o"
    for f in comp_visual comp_brush2 comp_effect comp_anim comp_shapes comp_batch comp_expr comp_eval comp_light comp_interact \
             dcomp_obj dcomp_render dcomp_surface dcomp_visual dcomp_textproxy dcomp_manip dcomp_wallpaper dcomp_main; do
      "$CC" "${FL[@]}" -c "src/$f.c" -o "$o/$f.o"; done
    for f in dcomp_tables dcomp_iids; do "$CC" "${FL[@]}" -c "gen/$f.c" -o "$o/$f.o"; done
    $NM "$o"/comp_*.o "$o"/dcomp_*.o | awk '$2=="T" && $3 ~ /^CI_/ {print $3}' | sort -u > "$o/defined.txt"
    cp gen/comp_stubs.c "$o/comp_stubs.c"
    python3 -I tools/strip_stubs.py "$o/comp_stubs.c" "$o/defined.txt"
    "$CC" "${FL[@]}" -c gen/comp_gen.c -o "$o/comp_gen.o"; "$CC" "${FL[@]}" -c "$o/comp_stubs.c" -o "$o/comp_stubs.o"
    "$CC" -shared -o "$out/dcomp/dcomp.dll" src/dcomp.def "$o"/*.o "-L$o" -lwinrt_string_api -ld3d11 -ldxgi -ld2d1 -ldwrite \
        -lwindowscodecs -lole32 -luuid -luser32 -lgdi32 -lkernel32 -static-libgcc )
fi
if has rtstub; then
  r="$src/rtstub"; g="$W/obj/rtstub"; mkdir -p "$g"
  python3 -I "$r/tools/gen_rtstub.py" "$g" "$r/classes.txt"
  run -O1 -shared -w "${RETAIL[@]}" -I "$r/src" -o "$out/wxrstub.dll" "$r"/src/*.c "$g/rt_gen.c" -static-libgcc \
      -lshell32 -lole32 -luuid -lwinhttp -lcrypt32
fi
if has wxrpkg; then
  p="$src/wxrpkg"; L="$out/layer"; mz="$p/third_party/miniz/src"
  mkdir -p "$L/Modules/Appx" "$L/licenses/miniz" "$L/licenses/storelib" "$L/data"
  run -O2 -Wall -Wno-unused-function -municode -static -I "$mz" -I "$p/src" -o "$L/wxrpkg.exe" "$p/src/wxrpkg.c" "$p/src/xml.c" \
      "$mz/miniz.c" -lbcrypt -lshlwapi -lxmllite -lole32 -luuid -lgdi32 -lwinhttp -lcrypt32 -lversion
  cp -f "$p"/ps/Appx/* "$L/Modules/Appx/"; cp -f "$p/ps/wxr-powershell.cmd" "$L/"
  cp -f "$mz/LICENSE" "$L/licenses/miniz/"
  cp -f "$p/third_party/storelib/WUIDRequest.xml" "$L/data/wu_sync_request.xml"
  cp -f "$p/third_party/storelib/LICENSE" "$p/third_party/storelib/README.txt" "$L/licenses/storelib/"
  printf 'WXR layer %s\r\n' "$VERSION" > "$L/layer.txt"
fi
if has wxrsetup; then
  s="$src/wxrsetup"; o="$out/wxrsetup"; mkdir -p "$o/data" "$o/licenses/wimlib"
  run -O2 -Wall -municode -static "-DWXR_VERSION=$VERSION" -I "$WIMINC" -o "$o/wxrsetup.exe" "$s/src/wxrsetup.c" "$s/src/udf.c" \
      "$s/src/hive.c" -ladvapi32 -lversion -lshell32 -lole32 -luuid
  wim="$deps/toolchain/wimlib/bin"
  if [ -f "$wim/libwim-15.dll" ]; then cp -f "$wim/libwim-15.dll" "$o/"; else echo "warning: $wim/libwim-15.dll missing (extract needs it)"; fi
  for f in COPYING.txt COPYING.GPLv3.txt COPYING.LGPLv3.txt COPYING.libdivsufsort-lite.txt; do [ -f "$wim/$f" ] && cp -f "$wim/$f" "$o/licenses/wimlib/"; done
  cp -f "$s"/data/*.txt "$o/data/"
fi
if has msa; then
  mkdir -p "$out/msa"; run -O2 -Wall -static -o "$out/msa/wxrsignin.exe" "$src/msa/wxrsignin.c" -lwinhttp -lcrypt32 -lshell32
fi
if has tools; then
  t="$out/tools"; mkdir -p "$t"
  run -O2 -w -o "$t/exprcheck.exe" "$W/tools/native/exprcheck.c" -static
  for n in symname symq; do run -O2 -w -o "$t/$n.exe" "$W/tools/native/$n.c" -ldbghelp -static; done
  [ -f "$deps/dbghelp.dll" ] && cp -f "$deps/dbghelp.dll" "$t/"
fi
if has installer; then
  i="$src/installer/WxrInstaller"
  mkdir -p "$W/obj"
  ( cd "$W/tools/compat" && x86_64-w64-mingw32-windres -O res -i installer_res.rc -o "$W/obj/installer_res.res" )
  ( cd "$i" && xbuild /nologo /v:minimal /p:Configuration=Release /p:ApplicationManifest= "/p:Win32Resource=$W/obj/installer_res.res" WxrInstaller.csproj )
fi
if has package; then
  pk="$out/package"; pl="$pk/layer"; rm -rf "$pk"; mkdir -p "$pl/override" "$pl/ordmap" "$pk/msa"
  rel="$src/installer/WxrInstaller/bin/Release"
  cp "$rel/WxrInstaller.exe" "$rel/WxrInstaller.exe.config" "$pk/"
  cp -r "$out/wxrsetup/." "$pk/"
  cp "$out/msa/wxrsignin.exe" "$pk/msa/"
  cp -r "$out/layer/." "$pl/"
  cp "$out/sysdll/wxrsys.dll" "$out/wxrstub.dll" "$out/wxr.exe" "$out/wxrsvc.exe" "$out/wxruninstall.exe" "$pl/"
  cp "$out/dcomp/dcomp.dll" "$pl/override/"
  cp "$W"/data/ordmap/*.txt "$pl/ordmap/"
  echo "package: $pk ($(find "$pk" -type f | wc -l) files, $(du -sh "$pk" | cut -f1))"
fi
echo 'build ok'
