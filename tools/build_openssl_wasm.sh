#!/usr/bin/env bash
# Builds the vendored OpenSSL's libcrypto for the web build (wasm32-wasi
# without threads) into one prefix, for Ed25519 verification.
# Configure runs this once per machine and pinned revision
# (third_party/openssl_wasm.cmake), as tools/build_quic.sh does natively.
# Whoever opens a page downloads it, and OpenSSL's table of algorithms holds
# every one it was built with in the program: so what Ed25519 does not need is
# left out where OpenSSL lets it be, error texts too, and the rest is built small.
# No threads, sockets, assembly, or modules: libcrypto alone. WASI's
# emulations stand in for the signals, clocks, process identity, and
# mappings OpenSSL still names, and cmake/openssl_wasi_shim.h for the
# chmod wasi-libc lacks; OpenSSL's own sources are unchanged.
#
#   tools/build_openssl_wasm.sh <prefix> <c compiler>
set -euo pipefail
cd "$(dirname "$0")/.."

prefix="$1"
compiler="$2"
root="$PWD"
# The machine is shared: the check's JOBS, not one job for each core. The
# native build and the web one may run at once, configured by different
# trees, so each takes half; trees waiting on the same build's lock use no
# processor.
jobs=$((${JOBS:-8} / 2))
[ "$jobs" -ge 1 ] || jobs=1
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

rm -rf "$prefix"
mkdir -p "$work/openssl"
# A page's program holds the names of its sources and of OpenSSL's own folders:
# those of a copy, and none there is (tools/build_quic.sh).
cp -R "$root/third_party/openssl" "$work/source"
cp "$root/cmake/openssl_wasi_shim.h" "$work/"
(
    cd "$work/openssl"
    CC="$compiler --target=wasm32-wasi" AR=llvm-ar-20 RANLIB=llvm-ranlib-20 perl "$work/source/Configure" \
        linux-generic32 no-asm no-threads no-shared no-sock no-dso no-ui-console no-afalgeng no-apps no-tests \
        no-engine no-async no-secure-memory no-dgram no-http no-ocsp no-cmp no-ct no-srp no-docs no-legacy \
        no-err no-tls no-comp no-cms no-ts no-rfc3779 no-ec2m no-dh no-dsa \
        no-ml-dsa no-ml-kem no-slh-dsa no-sm2 no-sm3 no-sm4 no-aria no-bf no-camellia no-cast no-chacha no-des \
        no-idea no-ocb no-rc2 no-rc4 no-seed no-siv no-argon2 no-blake2 no-cmac no-md4 no-mdc2 no-poly1305 \
        no-rmd160 no-scrypt no-siphash no-whirlpool -Oz \
        -D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS -D_WASI_EMULATED_GETPID -D_WASI_EMULATED_MMAN \
        -include"$work/openssl_wasi_shim.h" --prefix=/nonexistent --openssldir=/nonexistent/ssl --libdir=lib \
        no-autoload-config >"$work/openssl.log" 2>&1
    make -j"$jobs" build_generated >>"$work/openssl.log" 2>&1
    make -j"$jobs" libcrypto.a >>"$work/openssl.log" 2>&1
    mkdir -p "$prefix/lib" "$prefix/include"
    cp libcrypto.a "$prefix/lib/"
    cp -r "$root/third_party/openssl/include/openssl" "$prefix/include/"
    cp include/openssl/*.h "$prefix/include/openssl/"
) || { tail -30 "$work/openssl.log"; exit 1; }
touch "$prefix/complete"
