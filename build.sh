#!/usr/bin/env bash
# Builds drip into ./out.
#
#   ./build.sh app       out/drip.html, the app: open it in a browser
#   ./build.sh plugin    out/drip.vst3 for the computer this runs on (Linux, or a Mac with Apple silicon)
#   ./build.sh linux     adds this Linux computer's kind (Intel/AMD or ARM) to out/drip.vst3
#   ./build.sh windows | mac    adds one of those, both kinds, from x86-64 Linux
#
# Everything needs Blood 0.0.26 (https://blood-lang.org). Linux needs the X11 headers.
# From Linux, Windows also needs zig 0.17, clang and LLVM 18; the Mac needs those and lld 18.
set -euo pipefail
cd "$(dirname "$0")"
root=$PWD out=$PWD/out work=$PWD/out/work
zig=${ZIG:-zig}
warn="-Wall -Wextra"
mkdir -p "$work"
export BLOOD_CPU=${BLOOD_CPU:-generic} # so it also runs on computers older than this one

blood_build() { (cd "$root/core" && blood build drip "$@"); }

header() {
    blood_build --emit cdylib --emit-header "$work/drip.h" -o "$work/native"
    echo "#define DRIP_VERSION \"$(cat VERSION)\"" > "$work/version.h"
}

app() {
    blood_build --target wasm32-unknown-unknown --emit cdylib -o "$work/drip.wasm"
    python3 web/build.py "$work/drip.wasm" out/drip.html
}

bundle() { # folder, name, file
    mkdir -p "out/drip.vst3/Contents/$1" out/drip.vst3/Contents/Resources
    cp plugin/vst3_c_api.LICENSE.txt NOTICE licenses/Apache-2.0.txt out/drip.vst3/Contents/Resources/
    cp "$3" "out/drip.vst3/Contents/$1/$2"
}

linux() {
    local dir=$work/linux
    mkdir -p "$dir"
    blood_build --emit staticlib -o "$dir/core.a"
    ${CC:-cc} -std=c11 -D_GNU_SOURCE -O2 $warn -fPIC -fvisibility=hidden -shared -I"$work" \
        plugin/drip.c plugin/files.c plugin/window_x11.c "$dir/core.a" \
        -lX11 -lm -lpthread -ldl -Wl,-z,defs -Wl,--exclude-libs,ALL -Wl,--wrap=fmodf -s -o "$dir/drip.so"
    bundle "$(uname -m)-linux" drip.so "$dir/drip.so"
}

# Blood compiles for every system but asks for that system's own linker. This keeps the
# objects it hands to the linker, so that another one can join them.
objects() { # target, folder
    local dir=$2
    rm -rf "$dir"
    mkdir -p "$dir/bin" "$dir/objects"
    cat > "$dir/bin/clang" <<'W'
#!/usr/bin/env bash
for a in "$@"; do case $a in -c | --version | -v | -print* | -E) exec "$DRIP_CLANG" "$@" ;; esac; done
out= before=
for a in "$@"; do
    case $a in
        *.o) cp "$a" "$DRIP_OBJECTS/" ;;
        @*) for o in $(tr -d '"' < "${a#@}"); do [[ $o != *.o ]] || cp "$o" "$DRIP_OBJECTS/"; done ;;
    esac
    [[ $before != -o ]] || out=$a
    before=$a
done
: > "$out"
W
    chmod +x "$dir/bin/clang"
    cp "$dir/bin/clang" "$dir/bin/clang-18"
    DRIP_CLANG=$(command -v clang-18) DRIP_OBJECTS=$dir/objects PATH=$dir/bin:$PATH \
        blood_build --target "$1" --emit cdylib -o "$dir/unlinked" || true
    ls "$dir"/objects/*.o > /dev/null
}

windows_half() { # Blood's name, zig's name, dlltool's name, the folder
    local dir=$work/$4
    objects "windows-$1" "$dir"
    printf '%s\n' 'LIBRARY api-ms-win-core-synch-l1-2-0.dll' EXPORTS WaitOnAddress WakeByAddressSingle WakeByAddressAll > "$dir/sync.def"
    "$zig" dlltool -m "$3" -d "$dir/sync.def" -l "$dir/libsync.a"
    "$zig" cc -target "$2-windows-gnu" -std=c11 -O2 $warn -shared -s -I"$work" \
        plugin/drip.c plugin/files.c plugin/window_win32.c "$dir"/objects/*.o "$dir/libsync.a" \
        -lgdi32 -luser32 -lcomdlg32 -lole32 -lshell32 -luuid -o "$dir/drip.dll"
    bundle "$4" drip.vst3 "$dir/drip.dll"
}

windows() {
    windows_half x64 x86_64 i386:x86-64 x86_64-win &
    local other=$!
    windows_half arm64 aarch64 arm64 arm64-win
    wait $other
}

mac_plist() {
    bundle MacOS drip "$1"
    sed "s/VERSION/$(cat VERSION)/" plugin/mac/Info.plist > out/drip.vst3/Contents/Info.plist
    printf 'BNDL????' > out/drip.vst3/Contents/PkgInfo
}

empty_library() { # name, where a Mac keeps it
    cat <<T
--- !tapi-tbd
tbd-version:     4
targets:         [ x86_64-macos, arm64-macos ]
install-name:    '$2'
exports:
  - targets:         [ x86_64-macos, arm64-macos ]
    symbols:         [ _drip_unused_$1 ]
...
T
}

mac_half() { # Blood's name, zig's name, the linker's name
    local dir=$work/mac-$3 lib=$work/mac-lib
    objects "macos-$1" "$dir"
    "$zig" cc -target "$2-macos.15.0" -std=c11 -O2 $warn -fPIC -fvisibility=hidden -I"$work" -c plugin/drip.c -o "$dir/drip.o"
    "$zig" cc -target "$2-macos.15.0" -std=c11 -O2 $warn -fPIC -fvisibility=hidden -c plugin/files.c -o "$dir/files.o"
    "$zig" cc -target "$2-macos.15.0" -O2 $warn -fPIC -fvisibility=hidden -I"$work" -c plugin/window_mac.m -o "$dir/window.o"
    # AppKit's names are looked up when the plugin loads, as its lists of names come only with Xcode.
    ld64.lld-18 -arch "$3" -platform_version macos 15.0 15.0 -bundle -adhoc_codesign -dead_strip -S -undefined dynamic_lookup \
        -exported_symbol _GetPluginFactory -exported_symbol _bundleEntry -exported_symbol _bundleExit \
        "$dir/drip.o" "$dir/files.o" "$dir/window.o" "$dir"/objects/*.o "$lib"/*.tbd -o "$dir/drip"
}

mac() {
    local lib=$work/mac-lib libc
    mkdir -p "$lib"
    libc=$("$zig" env | sed -n 's/.*lib_dir.*"\(.*\)".*/\1/p')/libc/darwin/libSystem.tbd
    perl -0pe 's/,\s*arm64e\.x1-\w+//g; s/arm64e\.x1-\w+,\s*//g' "$libc" > "$lib/libSystem.tbd" # newer than lld 18 knows
    empty_library AppKit /System/Library/Frameworks/AppKit.framework/Versions/C/AppKit > "$lib/AppKit.tbd"
    empty_library QuartzCore /System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore > "$lib/QuartzCore.tbd"
    empty_library objc /usr/lib/libobjc.A.dylib > "$lib/objc.tbd"
    mac_half arm64 aarch64 arm64
    mac_half x64 x86_64 x86_64
    llvm-lipo-18 -create "$work/mac-arm64/drip" "$work/mac-x86_64/drip" -output "$work/drip-mac"
    mac_plist "$work/drip-mac"
}

mac_here() {
    local dir=$work/mac-here
    mkdir -p "$dir"
    blood_build --emit staticlib -o "$dir/core.a"
    clang -O2 $warn -fvisibility=hidden -bundle -I"$work" plugin/drip.c plugin/files.c plugin/window_mac.m "$dir/core.a" \
        -framework Cocoa -framework QuartzCore -o "$dir/drip"
    mac_plist "$dir/drip"
    codesign --force --sign - out/drip.vst3
}

case ${1:-} in
    app) app ;;
    linux | windows | mac) header; "$1" ;;
    plugin) header; if [[ $(uname) == Darwin ]]; then mac_here; else linux; fi ;;
    *) sed -n '2,10s/^# \{0,1\}//p' build.sh; exit 1 ;;
esac
