#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${PIPELANG_PREFIX:?Select the installed PipeLang prefix}"
: "${RUNNER_TEMP:?Select the CI proof directory}"

rustls="$RUNNER_TEMP/rustls-ffi"
crypto="$PWD/.ci-pipelang/modules/crypto/include"
crypto_archive="$RUNNER_TEMP/pipelang-crypto/release/libpipelang_crypto.a"
proof="$RUNNER_TEMP/pipeserve-rustls-native"
rustls_prefix="$proof/rustls"
crypto_prefix="$proof/crypto"

mkdir -p "$rustls_prefix/include" "$rustls_prefix/lib" "$crypto_prefix/include" "$crypto_prefix/lib"
cp "$rustls/include/rustls.h" "$rustls_prefix/include/rustls.h"
cp "$rustls/lib/librustls.a" "$rustls_prefix/lib/librustls_ffi.a"
cp "$crypto/pipelang_crypto.h" "$crypto/pipelang_crypto_stream.h" "$crypto_prefix/include/"
cp "$crypto_archive" "$crypto_prefix/lib/libpipelang_crypto.a"

digest() {
    checksum=$(sha256sum -- "$1") || return 1
    printf '%s\n' "${checksum%% *}"
}

rustls_header_sha=$(digest "$rustls_prefix/include/rustls.h")
rustls_archive_sha=$(digest "$rustls_prefix/lib/librustls_ffi.a")
crypto_header_sha=$(digest "$crypto_prefix/include/pipelang_crypto.h")
crypto_stream_header_sha=$(digest "$crypto_prefix/include/pipelang_crypto_stream.h")
crypto_archive_sha=$(digest "$crypto_prefix/lib/libpipelang_crypto.a")

cmake -S "$PWD/.ci-pipelang/modules/tls/rustls/native-binding" -B "$proof/build" \
    -DCMAKE_PREFIX_PATH="$PIPELANG_PREFIX" -DCMAKE_INSTALL_PREFIX="$proof/install" \
    -DPIPELANG_TLS_RUSTLS_PREFIX="$rustls_prefix" -DPIPELANG_TLS_CRYPTO_PREFIX="$crypto_prefix" \
    -DPIPELANG_TLS_RUSTLS_HEADER_SHA256="$rustls_header_sha" \
    -DPIPELANG_TLS_RUSTLS_ARCHIVE_SHA256="$rustls_archive_sha" \
    -DPIPELANG_TLS_CRYPTO_HEADER_SHA256="$crypto_header_sha" \
    -DPIPELANG_TLS_CRYPTO_STREAM_HEADER_SHA256="$crypto_stream_header_sha" \
    -DPIPELANG_TLS_CRYPTO_ARCHIVE_SHA256="$crypto_archive_sha"
cmake --build "$proof/build" --parallel 1
cmake --install "$proof/build"
