#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${PIPESERVE_PREFIX:?Select the installed PipeServe prefix}"
: "${PIPESERVE_COMMON_SHA256:?Pin the common client source descriptor}"
: "${PIPESERVE_NATIVE_SHA256:?Pin the native client source descriptor}"
: "${PIPELANG_PREFIX:?Select the installed PipeLang prefix}"
: "${PIPELANG_SDK_SHA256:?Pin the PipeLang SDK manifest}"
: "${PIPELANG_LINK_SDK:?Select the link SDK}"
: "${PIPELANG_LINK_SDK_SHA256:?Pin the link SDK manifest}"
: "${PIPELANG_TLS_DEPENDENCIES:?Select a TLS native dependency manifest}"
: "${PIPELANG_TLS_SHA256:?Pin the native dependency manifest}"
: "${PIPELANG_LLC:?Select the absolute LLVM compiler}"
: "${PIPESERVE_NATIVE_PROOF:?Select a fresh proof directory}"

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
mkdir "$PIPESERVE_NATIVE_PROOF"
references="$PIPESERVE_NATIVE_PROOF/references.json"

jq -n --arg sdk "$PIPELANG_SDK_SHA256" \
    --arg common "$PIPESERVE_PREFIX/share/pipeserve/client" --arg common_pin "$PIPESERVE_COMMON_SHA256" \
    --arg native "$PIPESERVE_PREFIX/share/pipeserve/client-native" --arg native_pin "$PIPESERVE_NATIVE_SHA256" '
    {
        protocol: "pipelang.source-library-references.v1",
        libraries: (
            (["PipeLang.Native", "PipeLang.Networking", "PipeLang.Tls", "PipeLang.Processes", "PipeLang.Json"] |
                map({sdk_library: ., sdk_manifest_sha256: $sdk})) +
            [{root: $common, descriptor: "library.json", sha256: $common_pin},
             {root: $native, descriptor: "library.json", sha256: $native_pin}]
        )
    }' > "$references"

compile() {
    name=$1
    "$PIPELANG_PREFIX/bin/pipelang" build \
        --project-root "$root" --project-entry "$name.pipe" --source-libraries "$references" \
        --sdk-prefix "$PIPELANG_PREFIX" --sdk-manifest "$PIPELANG_PREFIX/share/pipelang-model/sdk-manifest.json" \
        --sdk-manifest-sha256 "$PIPELANG_SDK_SHA256" --native-dependencies "$PIPELANG_TLS_DEPENDENCIES" \
        --native-dependencies-sha256 "$PIPELANG_TLS_SHA256" --link-sdk "$PIPELANG_LINK_SDK" \
        --link-sdk-sha256 "$PIPELANG_LINK_SDK_SHA256" --llc "$PIPELANG_LLC" --linker /usr/bin/ld \
        --entry "NativeHttpClientProof.$name.Run" --profile release --target linux-x64 \
        --output "$PIPESERVE_NATIVE_PROOF/$name"
}

compile ClientContract

compile McpSmoke
compile CancelledClient
compile WireRequest
compile StreamingPeer
compile BrowserPeer
compile CatalogPeer
compile McpDescriptors
