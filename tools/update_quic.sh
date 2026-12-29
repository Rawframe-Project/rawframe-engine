#!/usr/bin/env bash
# Replaces third_party/msquic and third_party/openssl with the sources of one
# exact MsQuic revision, the XDP for Windows revision it pins as its submodule,
# and one exact OpenSSL revision, taken from upstream's archives and pruned to
# what a static library build reads. MsQuic pins an OpenSSL too, but moves that
# pin later than OpenSSL mends itself: take the newest release of its series.
#
#   tools/update_quic.sh <msquic revision> <xdp-for-windows revision> <openssl revision>
set -euo pipefail
cd "$(dirname "$0")/.."

msquic_revision="$1"
xdp_revision="$2"
openssl_revision="$3"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

fetch() {
    curl -fsSL "https://codeload.github.com/$1/tar.gz/$2" | tar -xz -C "$work"
}

fetch microsoft/msquic "$msquic_revision"
fetch microsoft/xdp-for-windows "$xdp_revision"
fetch openssl/openssl "$openssl_revision"
msquic_source="$(echo "$work"/msquic-*)"
xdp_source="$(echo "$work"/xdp-for-windows-*)"
openssl_source="$(echo "$work"/openssl-*)"

# MsQuic: the build files, the library, and its notices. Tests, tools,
# samples, bindings, and submodules are not read by a library build.
rm -rf third_party/msquic
mkdir -p third_party/msquic/src
cp -r "$msquic_source"/{cmake,CMakeLists.txt,version.json,LICENSE,THIRD-PARTY-NOTICES} third_party/msquic/
cp -r "$msquic_source"/src/{bin,core,generated,inc,manifest,platform} third_party/msquic/src/
# Windows profile-guided optimisation data: binary, and read by nothing here.
rm -rf third_party/msquic/src/bin/win*/pgo_*
# The headers its Windows build reads of XDP for Windows.
xdp=third_party/msquic/submodules/xdp-for-windows
mkdir -p "$xdp/published"
cp "$xdp_source/LICENSE" "$xdp/"
cp -r "$xdp_source/published/external" "$xdp/published/"
# What is ours in it: a listener on a loopback address binds to that address
# alone, not to every network of the machine. Upstream filters by the address
# and has no setting for it (2.6.5). Refused where upstream's lines have moved.
patch -p1 --fuzz=0 --no-backup-if-mismatch -d third_party/msquic <tools/msquic.patch

# OpenSSL: Configure reads every build.info, so documentation and fuzzing
# keep theirs; the rest of those directories, the tests, and the demos go.
rm -rf third_party/openssl
cp -r "$openssl_source" third_party/openssl
rm -rf third_party/openssl/{test,demos}
# The command-line programs' sample keys and certificates: not built, and
# private keys have no place in this repository even as examples.
rm -f third_party/openssl/apps/*.pem
find third_party/openssl/doc third_party/openssl/fuzz -type f ! -name build.info -delete
find third_party/openssl -type d -empty -delete

echo "third_party/msquic is now $msquic_revision with XDP for Windows $xdp_revision,"
echo "and third_party/openssl is $openssl_revision;"
echo "update the table in docs/operations/dependencies.md"
