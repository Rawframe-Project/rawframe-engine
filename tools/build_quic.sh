#!/usr/bin/env bash
# Builds the vendored OpenSSL and MsQuic into one prefix, as static libraries.
# Configure runs this once per machine and pinned revision (third_party/
# quic.cmake): the result is the same for every build tree, and building
# OpenSSL for each of six presets would cost more than the engine does.
#
#   tools/build_quic.sh <prefix> <c compiler> <c++ compiler> [<android ndk> <api level>]
#   tools/build_quic.sh <prefix> <c compiler> <c++ compiler> ios-simulator <deployment target>
#
# Given an NDK and an API level, it builds both for 64-bit ARM Android:
# OpenSSL by its android-arm64 target, MsQuic through the NDK's CMake
# toolchain. Given ios-simulator, both for the iOS simulator on 64-bit ARM,
# with Xcode's clang, as C needs no C++ library.
set -euo pipefail
cd "$(dirname "$0")/.."

prefix="$1"
compiler="$2"
cxx_compiler="$3"
android_ndk="${4:-}"
android_api="${5:-}"
ios=""
if [ "$android_ndk" = ios-simulator ]; then
    ios="$android_api"
    android_ndk=""
    android_api=""
fi
root="$PWD/third_party"
# The machine is shared: the check's JOBS, not one job for each core. The
# native build and the web one may run at once, configured by different
# trees, so each takes half; trees waiting on the same build's lock use no
# processor. No quotes inside the arithmetic: macOS's bash 3.2 refuses
# them.
jobs=$((${JOBS:-8} / 2))
[ "$jobs" -ge 1 ] || jobs=1
# OpenSSL's name for this machine, or Android's.
case "$(if [ -n "$android_ndk" ]; then echo Android; elif [ -n "$ios" ]; then echo iOS; else echo "$(uname -s)-$(uname -m)"; fi)" in
    Android) openssl_target=android-arm64 ;;
    iOS) openssl_target=iossimulator-arm64-xcrun ;;
    Linux-x86_64) openssl_target=linux-x86_64 ;;
    Linux-aarch64) openssl_target=linux-aarch64 ;;
    Darwin-arm64) openssl_target=darwin64-arm64-cc ;;
    Darwin-x86_64) openssl_target=darwin64-x86_64-cc ;;
    MINGW64_NT*-x86_64 | MSYS_NT*-x86_64) openssl_target=VC-WIN64A ;;
    *) echo "build_quic: no OpenSSL target for $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac
# Windows builds both with MSVC from Git's bash, inside a developer
# environment: OpenSSL through its own perl and nmake, since Git's perl
# is not the Windows perl OpenSSL's Configure asks for, and both with the
# dynamic C runtime the engine uses.
windows=0
case "$openssl_target" in VC-*) windows=1 ;; esac
# Git's /usr/bin holds a GNU link that would shadow MSVC's linker.
if [ "$windows" = 1 ]; then
    PATH="$(dirname "$(cygpath -u "$compiler")"):$PATH"
    export PATH
fi
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
# A compiler cache told of a base folder names what lies in it by the way there
# from where it builds, which the maps below would not know: a program then held
# the builder's folders after all. Here it hands every path on as it stands.
export CCACHE_BASEDIR=

rm -rf "$prefix"
mkdir -p "$work/openssl" "$work/msquic"

# OpenSSL builds out of tree. No shared objects, tests, docs, or programs:
# MsQuic links the two libraries and nothing else.
#
# A program that links them holds the name of every source file and of the
# folders OpenSSL is told it is installed in, and is given to players: neither
# may tell whose machine built it. So OpenSSL is configured for a folder there
# is none of and that only an administrator can make, so nobody puts a
# configuration or a provider there for a game to load; it reads no
# configuration by itself, and is moved to the prefix. Its sources are copied
# beside where it builds, which it then names them from: from anywhere else it
# names them by the way there, through the builder's folders. For MsQuic the
# compiler leaves the tree's root out.
nowhere=/nonexistent
[ "$windows" = 0 ] || nowhere="C:/Windows/nonexistent"
neutral=(--prefix="$nowhere" --openssldir="$nowhere/ssl" --libdir=lib no-autoload-config)
cp -R "$root/openssl" "$work/source"
sources="$work/source"
if [ "$windows" = 1 ]; then
    rooted="$(cygpath -w "$PWD")"
    (
        cd "$work/openssl"
        # A header names itself by its whole path all the same.
        export _CL_="-d1trimfile:\"$(cygpath -wl "$work")\\\\\""
        CC=cl "${RAWFRAME_PERL:-perl}" ../source/Configure "$openssl_target" \
            no-shared no-tests no-docs no-apps no-asm \
            "${neutral[@]}" \
            >"$work/openssl.log" 2>&1
        nmake -nologo build_libs >>"$work/openssl.log" 2>&1
        nmake -nologo install_dev "DESTDIR=$(cygpath -w "$work/installed")" >>"$work/openssl.log" 2>&1
    ) || { tail -30 "$work/openssl.log"; exit 1; }
elif [ -n "$android_ndk" ]; then
    # OpenSSL finds the NDK's clang on the path and names its target itself.
    (
        cd "$work/openssl"
        export ANDROID_NDK_ROOT="$android_ndk"
        PATH="$android_ndk/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
        CC=clang perl "$sources/Configure" "$openssl_target" no-shared no-tests no-docs no-apps \
            -D__ANDROID_API__="$android_api" "${neutral[@]}" -fPIC >"$work/openssl.log" 2>&1
        make -j"$jobs" build_libs >>"$work/openssl.log" 2>&1
        make install_dev DESTDIR="$work/installed" >>"$work/openssl.log" 2>&1
    ) || { tail -30 "$work/openssl.log"; exit 1; }
elif [ -n "$ios" ]; then
    # OpenSSL's xcrun targets find the SDK's clang and sysroot themselves.
    (
        cd "$work/openssl"
        perl "$sources/Configure" "$openssl_target" no-shared no-tests no-docs no-apps \
            -mios-simulator-version-min="$ios" "${neutral[@]}" >"$work/openssl.log" 2>&1
        make -j"$jobs" build_libs >>"$work/openssl.log" 2>&1
        make install_dev DESTDIR="$work/installed" >>"$work/openssl.log" 2>&1
    ) || { tail -30 "$work/openssl.log"; exit 1; }
else
    (
        cd "$work/openssl"
        CC="$compiler" perl "$sources/Configure" "$openssl_target" no-shared no-tests no-docs no-apps \
            "${neutral[@]}" -fPIC >"$work/openssl.log" 2>&1
        make -j"$jobs" build_libs >>"$work/openssl.log" 2>&1
        make install_dev DESTDIR="$work/installed" >>"$work/openssl.log" 2>&1
    ) || { tail -30 "$work/openssl.log"; exit 1; }
fi
mkdir -p "$prefix"
mv "$work/installed${nowhere#C:}/include" "$work/installed${nowhere#C:}/lib" "$prefix/"

# MsQuic with OpenSSL as its TLS library, logging compiled out. Its warning
# flags are chosen by the C++ compiler, so that is named too. It builds with
# warnings as errors, and MSVC 14.51's range analysis (C28020) finds what
# older compilers did not in code this engine does not change: MSVC reads
# _CL_ after the command line, so -WX- there outlasts MsQuic's /WX, and -GL-
# its whole-program optimization, whose objects only MSVC's own linker reads.
# Written with a dash, since Git's bash turns /WX- into a path for Windows
# programs.
(
    if [ "$windows" = 1 ]; then
        export _CL_="-WX- -GL- -d1trimfile:\"$rooted\\\\\""
    fi
    compilers=(-DCMAKE_C_COMPILER="$compiler" -DCMAKE_CXX_COMPILER="$cxx_compiler")
    if [ -n "$android_ndk" ]; then
        # The NDK's toolchain looks for libraries in its sysroot alone;
        # OpenSSL's are in the prefix.
        compilers=(-DCMAKE_TOOLCHAIN_FILE="$android_ndk/build/cmake/android.toolchain.cmake"
                   -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-"$android_api"
                   -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=BOTH)
    elif [ -n "$ios" ]; then
        compilers=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_SYSTEM_PROCESSOR=arm64 -DCMAKE_OSX_SYSROOT=iphonesimulator
                   -DCMAKE_OSX_ARCHITECTURES=arm64
                   -DCMAKE_OSX_DEPLOYMENT_TARGET="$ios" -DCMAKE_C_COMPILER="$(xcrun -f clang)"
                   -DCMAKE_CXX_COMPILER="$(xcrun -f clang++)" -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=BOTH
                   -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH)
    fi
    if [ "$windows" = 0 ]; then
        # In quotes, since CMake splits the flags at a space.
        leave="-ffile-prefix-map=\"$PWD/\"="
        compilers+=(-DCMAKE_C_FLAGS="$leave" -DCMAKE_CXX_FLAGS="$leave")
    fi
    cmake -S "$root/msquic" -B "$work/msquic" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        "${compilers[@]}" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DQUIC_TLS_LIB=openssl -DQUIC_OPENSSL_INCLUDE_DIR="$prefix/include" \
        -DQUIC_OPENSSL_LIB_DIR="$prefix/lib" -DQUIC_BUILD_SHARED=OFF -DQUIC_BUILD_TEST=OFF \
        -DQUIC_BUILD_TOOLS=OFF -DQUIC_BUILD_PERF=OFF -DQUIC_ENABLE_LOGGING=OFF \
        -DQUIC_STATIC_LINK_CRT=OFF -DQUIC_STATIC_LINK_PARTIAL_CRT=OFF >"$work/msquic.log" 2>&1
    cmake --build "$work/msquic" -j"$jobs" >>"$work/msquic.log" 2>&1
) || { tail -30 "$work/msquic.log"; exit 1; }

# The MsQuic headers are read from third_party/msquic/src/inc.
if [ "$windows" = 1 ]; then
    cp "$work/msquic/bin/Release/msquic.lib" "$prefix/lib/"
else
    cp "$work/msquic/bin/Release/libmsquic.a" "$prefix/lib/"
fi
touch "$prefix/complete"
