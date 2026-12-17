#!/bin/sh
set -eu

: "${RUNNER_TEMP:?Select a temporary runner directory}"
provider=${1:?Select OpenSSL or Rustls}
export PIPE_SERVE_TLS_BACKEND="$provider"

case "$provider" in
    OpenSSL)
        triplet=$(/usr/bin/c++ -print-multiarch)
        export PIPE_SERVE_OPENSSL_INCLUDE=/usr/include
        export PIPE_SERVE_OPENSSL_ARCH_INCLUDE="/usr/include/$triplet"
        export PIPE_SERVE_OPENSSL_SSL_LIBRARY="/usr/lib/$triplet/libssl.so"
        export PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY="/usr/lib/$triplet/libcrypto.so"
        ;;
    Rustls)
        if [ -n "${PIPE_SERVE_RUSTLS_INPUTS:-}" ]; then
            # Reuse the verified native inputs for compatibility qualification on this runner.
            inputs=$PIPE_SERVE_RUSTLS_INPUTS
            # Reproduce RustlsInputs.WriteChecksums so missing, duplicate and extra entries fail.
            (
                cd "$inputs"
                actual=$(sha256sum -- \
                    rustls/include/rustls.h \
                    rustls/lib/librustls_ffi.a \
                    crypto/include/pipelang_crypto.h \
                    crypto/include/pipelang_crypto_stream.h \
                    crypto/Cargo.lock \
                    crypto/lib/libpipelang_crypto.a)
                printf '%s\n' "$actual" | cmp - checksums.sha256
            )

            export PIPE_SERVE_RUSTLS_HEADER="$inputs/rustls/include/rustls.h"
            export PIPE_SERVE_RUSTLS_LIBRARY="$inputs/rustls/lib/librustls_ffi.a"
            export PIPE_SERVE_CRYPTO_HEADER="$inputs/crypto/include/pipelang_crypto.h"
            export PIPE_SERVE_CRYPTO_LIBRARY="$inputs/crypto/lib/libpipelang_crypto.a"
        else
            rustls_archive="$RUNNER_TEMP/rustls-ffi-x86_64-linux-gnu.zip"
            rustls_prefix="$RUNNER_TEMP/rustls-ffi"
            curl --fail --silent --show-error --location --retry 3 \
                https://github.com/rustls/rustls-ffi/releases/download/v0.15.7/rustls-ffi-x86_64-linux-gnu.zip \
                --output "$rustls_archive"
            printf '%s  %s\n' 855ce5017c7f37ea505e343dd4bfc84c6591e635eb35bbfd931f14bbb61b426e \
                "$rustls_archive" | sha256sum --check
            unzip -q "$rustls_archive" -d "$rustls_prefix"

            crypto_source="$PWD/.ci-pipelang/modules/crypto"
            crypto_build="$RUNNER_TEMP/pipelang-crypto"
            # The release archive includes Rust's static standard library. Use its
            # exact compiler for the second static library so the linker shares it.
            rustup toolchain install 1.99.1 --profile minimal
            rustc +1.99.1 -Vv | grep -Fx 'commit-hash: 58cf8f9c35b355199727627d07ae34a4e2846d67'
            cargo +1.99.1 build --locked --release --jobs 1 \
                --manifest-path "$crypto_source/Cargo.toml" --target-dir "$crypto_build"

            export PIPE_SERVE_RUSTLS_HEADER="$rustls_prefix/include/rustls.h"
            export PIPE_SERVE_RUSTLS_LIBRARY="$rustls_prefix/lib/librustls.a"
            export PIPE_SERVE_CRYPTO_HEADER="$crypto_source/include/pipelang_crypto.h"
            export PIPE_SERVE_CRYPTO_LIBRARY="$crypto_build/release/libpipelang_crypto.a"
        fi
        PIPE_SERVE_RUSTLS_HEADER_SHA256=$(sha256sum "$PIPE_SERVE_RUSTLS_HEADER" | cut -d' ' -f1)
        PIPE_SERVE_RUSTLS_LIBRARY_SHA256=$(sha256sum "$PIPE_SERVE_RUSTLS_LIBRARY" | cut -d' ' -f1)
        PIPE_SERVE_CRYPTO_HEADER_SHA256=$(sha256sum "$PIPE_SERVE_CRYPTO_HEADER" | cut -d' ' -f1)
        PIPE_SERVE_CRYPTO_LIBRARY_SHA256=$(sha256sum "$PIPE_SERVE_CRYPTO_LIBRARY" | cut -d' ' -f1)
        export PIPE_SERVE_RUSTLS_HEADER_SHA256 PIPE_SERVE_RUSTLS_LIBRARY_SHA256
        export PIPE_SERVE_CRYPTO_HEADER_SHA256 PIPE_SERVE_CRYPTO_LIBRARY_SHA256
        ;;
    *)
        echo 'Select OpenSSL or Rustls explicitly' >&2
        exit 2
        ;;
esac

export PIPE_SERVE_PROOF="$RUNNER_TEMP/pipeserve-$provider"
if sh workflows/build/assets/scripts/run.sh test; then
    cat "$PIPE_SERVE_PROOF/job.output"
else
    result=$?
    if [ -f "$PIPE_SERVE_PROOF/job.output" ]; then
        tail -c 16000 "$PIPE_SERVE_PROOF/job.output" >&2
    fi
    exit "$result"
fi
