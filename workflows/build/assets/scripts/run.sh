#!/bin/sh
set -eu
source_root=$(CDPATH='' cd -- "$(dirname -- "$0")/../../../.." && pwd)
cd "$source_root"
: "${PIPE_SERVE_SDK_PREFIX:?Select an exact installed PipeLang SDK}"
: "${PIPE_SERVE_SDK_MANIFEST_SHA256:?Pin the installed SDK manifest SHA256}"
: "${PIPE_SERVE_PROOF:?Select a fresh absolute proof directory}"
: "${PIPE_SERVE_TLS_BACKEND:?Select OpenSSL or Rustls explicitly}"
case "$PIPE_SERVE_TLS_BACKEND" in
    OpenSSL)
        : "${PIPE_SERVE_OPENSSL_INCLUDE:?Select exact OpenSSL headers}"
        : "${PIPE_SERVE_OPENSSL_ARCH_INCLUDE:?Select exact OpenSSL architecture headers}"
        : "${PIPE_SERVE_OPENSSL_SSL_LIBRARY:?Select exact OpenSSL SSL library}"
        : "${PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY:?Select exact OpenSSL crypto library}"
        ;;
    Rustls)
        : "${PIPE_SERVE_RUSTLS_HEADER:?Select exact rustls-ffi header}"
        : "${PIPE_SERVE_RUSTLS_HEADER_SHA256:?Pin rustls-ffi header}"
        : "${PIPE_SERVE_RUSTLS_LIBRARY:?Select exact rustls-ffi static library}"
        : "${PIPE_SERVE_RUSTLS_LIBRARY_SHA256:?Pin rustls-ffi library}"
        : "${PIPE_SERVE_CRYPTO_HEADER:?Select exact generic crypto header}"
        : "${PIPE_SERVE_CRYPTO_HEADER_SHA256:?Pin generic crypto header}"
        : "${PIPE_SERVE_CRYPTO_LIBRARY:?Select exact generic crypto static library}"
        : "${PIPE_SERVE_CRYPTO_LIBRARY_SHA256:?Pin generic crypto library}"
        ;;
    *) echo 'Select OpenSSL or Rustls explicitly; no fallback' >&2; exit 2 ;;
esac
sanitize=${PIPE_SERVE_SANITIZE:-OFF}
case "$sanitize" in ON|OFF) ;; *) echo 'SANITIZE must be ON or OFF' >&2; exit 2 ;; esac
case "$PIPE_SERVE_PROOF" in
    /*) ;;
    *) echo 'Proof must be absolute' >&2; exit 1 ;;
esac
case "$PIPE_SERVE_PROOF/" in
    "$PWD/"*) echo 'Proof must be outside source' >&2; exit 1 ;;
esac
sdk_hash_file=${PIPE_SERVE_SDK_HASH_FILE:-"$source_root/sdk.sha256"}
case "$sdk_hash_file" in
    /*) ;;
    *) echo 'SDK hash file must be absolute' >&2; exit 1 ;;
esac
(cd "$PIPE_SERVE_SDK_PREFIX" && sha256sum -c "$sdk_hash_file")
actual=$(sha256sum "$PIPE_SERVE_SDK_PREFIX/share/pipelang-model/sdk-manifest.json" | cut -d' ' -f1)
test "$actual" = "$PIPE_SERVE_SDK_MANIFEST_SHA256"
runner="$PIPE_SERVE_SDK_PREFIX/bin/pipelang-contained"
operation=${1:-test}
case "$operation" in build|test) ;; *) exit 2 ;; esac
if [ "${2:-}" != --inside ]; then
    mkdir "$PIPE_SERVE_PROOF"
    exec "$runner" job --output "$PIPE_SERVE_PROOF/job" --estate "$PIPE_SERVE_PROOF" --timeout 900 -- \
        /usr/bin/env PATH=/usr/bin:/bin \
        PIPE_SERVE_SDK_HASH_FILE="$sdk_hash_file" \
        PIPE_SERVE_SDK_PREFIX="$PIPE_SERVE_SDK_PREFIX" \
        PIPE_SERVE_SDK_MANIFEST_SHA256="$PIPE_SERVE_SDK_MANIFEST_SHA256" \
        PIPE_SERVE_PROOF="$PIPE_SERVE_PROOF" \
        PIPE_SERVE_POLICY_LINK_SDK="${PIPE_SERVE_POLICY_LINK_SDK:-}" \
        PIPE_SERVE_POLICY_LLC="${PIPE_SERVE_POLICY_LLC:-}" \
        PIPE_SERVE_TLS_BACKEND="$PIPE_SERVE_TLS_BACKEND" PIPE_SERVE_SANITIZE="$sanitize" \
        PIPE_SERVE_OPENSSL_INCLUDE="${PIPE_SERVE_OPENSSL_INCLUDE:-}" \
        PIPE_SERVE_OPENSSL_ARCH_INCLUDE="${PIPE_SERVE_OPENSSL_ARCH_INCLUDE:-}" \
        PIPE_SERVE_OPENSSL_SSL_LIBRARY="${PIPE_SERVE_OPENSSL_SSL_LIBRARY:-}" \
        PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY="${PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY:-}" \
        PIPE_SERVE_RUSTLS_HEADER="${PIPE_SERVE_RUSTLS_HEADER:-}" \
        PIPE_SERVE_RUSTLS_HEADER_SHA256="${PIPE_SERVE_RUSTLS_HEADER_SHA256:-}" \
        PIPE_SERVE_RUSTLS_LIBRARY="${PIPE_SERVE_RUSTLS_LIBRARY:-}" \
        PIPE_SERVE_RUSTLS_LIBRARY_SHA256="${PIPE_SERVE_RUSTLS_LIBRARY_SHA256:-}" \
        PIPE_SERVE_CRYPTO_HEADER="${PIPE_SERVE_CRYPTO_HEADER:-}" \
        PIPE_SERVE_CRYPTO_HEADER_SHA256="${PIPE_SERVE_CRYPTO_HEADER_SHA256:-}" \
        PIPE_SERVE_CRYPTO_LIBRARY="${PIPE_SERVE_CRYPTO_LIBRARY:-}" \
        PIPE_SERVE_CRYPTO_LIBRARY_SHA256="${PIPE_SERVE_CRYPTO_LIBRARY_SHA256:-}" \
        /bin/sh "$PWD/workflows/build/assets/scripts/run.sh" "$operation" --inside
fi
: "${CONTAINED_JOB_SLICE:?A verified aggregate containment job is required}"
mkdir "$PIPE_SERVE_PROOF/units"
unit() {
    name=$1
    shift
    prefix="$PIPE_SERVE_PROOF/units/$name"
    if "$runner" unit --output "$prefix" --estate "$PIPE_SERVE_PROOF" --timeout 600 -- "$@" > "$prefix.launcher.log" 2>&1; then
        echo "$name: passed"
        return
    fi
    if [ -f "$prefix.output" ]; then
        tail -c 6000 "$prefix.output" >&2
    fi
    tail -c 3000 "$prefix.launcher.log" >&2
    exit 1
}
compatibility_client=OFF
if [ "$operation" = test ]; then
    compatibility_client=ON
fi
unit configure /usr/bin/cmake -S "$PWD" -B "$PIPE_SERVE_PROOF/build" \
    -DCMAKE_BUILD_TYPE=Debug "-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g0" \
    -DCMAKE_PREFIX_PATH="$PIPE_SERVE_SDK_PREFIX" \
    -DCMAKE_INSTALL_PREFIX="$PIPE_SERVE_PROOF/install" \
    -DPIPE_SERVE_TLS_BACKEND="$PIPE_SERVE_TLS_BACKEND" -DPIPE_SERVE_SANITIZE="$sanitize" \
    -DPIPE_SERVE_BUILD_CLIENT="$compatibility_client" \
    -DPIPE_SERVE_OPENSSL_INCLUDE="${PIPE_SERVE_OPENSSL_INCLUDE:-}" \
    -DPIPE_SERVE_OPENSSL_ARCH_INCLUDE="${PIPE_SERVE_OPENSSL_ARCH_INCLUDE:-}" \
    -DPIPE_SERVE_OPENSSL_SSL_LIBRARY="${PIPE_SERVE_OPENSSL_SSL_LIBRARY:-}" \
    -DPIPE_SERVE_OPENSSL_CRYPTO_LIBRARY="${PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY:-}" \
    -DPIPE_SERVE_RUSTLS_HEADER="${PIPE_SERVE_RUSTLS_HEADER:-}" \
    -DPIPE_SERVE_RUSTLS_HEADER_SHA256="${PIPE_SERVE_RUSTLS_HEADER_SHA256:-}" \
    -DPIPE_SERVE_RUSTLS_LIBRARY="${PIPE_SERVE_RUSTLS_LIBRARY:-}" \
    -DPIPE_SERVE_RUSTLS_LIBRARY_SHA256="${PIPE_SERVE_RUSTLS_LIBRARY_SHA256:-}" \
    -DPIPE_SERVE_CRYPTO_HEADER="${PIPE_SERVE_CRYPTO_HEADER:-}" \
    -DPIPE_SERVE_CRYPTO_HEADER_SHA256="${PIPE_SERVE_CRYPTO_HEADER_SHA256:-}" \
    -DPIPE_SERVE_CRYPTO_LIBRARY="${PIPE_SERVE_CRYPTO_LIBRARY:-}" \
    -DPIPE_SERVE_CRYPTO_LIBRARY_SHA256="${PIPE_SERVE_CRYPTO_LIBRARY_SHA256:-}"
unit build /usr/bin/cmake --build "$PIPE_SERVE_PROOF/build" --parallel 1
if [ "$operation" = test ]; then
    unit protocol /usr/bin/ctest --test-dir "$PIPE_SERVE_PROOF/build" --output-on-failure
    unit tls /bin/sh "$PWD/workflows/test/assets/scripts/tls.sh" "$PIPE_SERVE_PROOF/build/pipeserve-tls-fixture" "$PIPE_SERVE_PROOF/tls"
fi
unit install /usr/bin/cmake --install "$PIPE_SERVE_PROOF/build"
if [ "$operation" = test ]; then
    unit installed-client-configure /usr/bin/cmake -S "$PWD/tests/installed-client" \
        -B "$PIPE_SERVE_PROOF/client-consumer" \
        -DCMAKE_PREFIX_PATH="$PIPE_SERVE_PROOF/install;$PIPE_SERVE_SDK_PREFIX"
    unit installed-client-build /usr/bin/cmake --build "$PIPE_SERVE_PROOF/client-consumer" --parallel 1
    unit installed-client-test /usr/bin/ctest --test-dir "$PIPE_SERVE_PROOF/client-consumer" --output-on-failure
    if [ "$PIPE_SERVE_TLS_BACKEND" = OpenSSL ] && [ -n "${PIPE_SERVE_POLICY_LINK_SDK:-}" ]; then
        : "${PIPE_SERVE_POLICY_LLC:?Select the native LLVM compiler for the policy test}"
        policy_source="$PIPE_SERVE_PROOF/install/share/pipeserve/client"
        policy_source_digest=$(sha256sum "$policy_source/library.json" | cut -d' ' -f1)
        policy_link_digest=$(cat "$PIPE_SERVE_POLICY_LINK_SDK/link-sdk.sha256")
        policy_references="$PIPE_SERVE_PROOF/native-policy-libraries.json"
        jq -n --arg root "$policy_source" --arg digest "$policy_source_digest" '
            {
                protocol: "pipelang.source-library-references.v1",
                libraries: [{root: $root, descriptor: "library.json", sha256: $digest}]
            }' > "$policy_references"
        policy_executable="$PIPE_SERVE_PROOF/native-policy"
        unit native-policy-build "$PIPE_SERVE_SDK_PREFIX/bin/pipelang" build \
            --project-root "$PWD/tests/native-client-policy" --project-entry PolicyContract.pipe \
            --source-libraries "$policy_references" --sdk-prefix "$PIPE_SERVE_SDK_PREFIX" \
            --sdk-manifest "$PIPE_SERVE_SDK_PREFIX/share/pipelang-model/sdk-manifest.json" \
            --sdk-manifest-sha256 "$PIPE_SERVE_SDK_MANIFEST_SHA256" \
            --target linux-x64 --profile release --entry ClientPolicyTests.PolicyContract.Run \
            --llc "$PIPE_SERVE_POLICY_LLC" --linker /usr/bin/ld \
            --link-sdk "$PIPE_SERVE_POLICY_LINK_SDK" --link-sdk-sha256 "$policy_link_digest" \
            --output "$policy_executable"
        unit native-policy-test /bin/sh -eu -c 'test "$(timeout 10s "$1")" = 0' sh "$policy_executable"
    fi
fi
printf 'Installed %s native contract2 source candidate: %s\n' "$PIPE_SERVE_TLS_BACKEND" "$PIPE_SERVE_PROOF/install"
