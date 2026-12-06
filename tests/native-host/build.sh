#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${PIPESERVE_PREFIX:?Select the installed PipeServe prefix}"
: "${PIPESERVE_HOST_SHA256:?Pin the installed host descriptor}"
: "${PIPELANG_PREFIX:?Select the installed PipeLang prefix}"
: "${PIPELANG_SDK_SHA256:?Pin the PipeLang SDK manifest}"
: "${PIPELANG_LINK_SDK:?Select the link SDK}"
: "${PIPELANG_LINK_SDK_SHA256:?Pin the link SDK manifest}"
: "${PIPELANG_LLC:?Select the absolute LLVM compiler}"
: "${PIPESERVE_HOST_PROOF:?Select a fresh proof directory}"

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
mkdir "$PIPESERVE_HOST_PROOF"
references="$PIPESERVE_HOST_PROOF/references.json"
jq -n --arg sdk "$PIPELANG_SDK_SHA256" \
    --arg host "$PIPESERVE_PREFIX/share/pipeserve/host" --arg host_pin "$PIPESERVE_HOST_SHA256" '
    {
        protocol: "pipelang.source-library-references.v1",
        libraries: [
            {sdk_library: "PipeLang.Native", sdk_manifest_sha256: $sdk},
            {root: $host, descriptor: "library.json", sha256: $host_pin}
        ]
    }' > "$references"

"$PIPELANG_PREFIX/bin/pipelang" build \
    --project-root "$project" --project-entry HostContract.pipe --source-libraries "$references" \
    --sdk-prefix "$PIPELANG_PREFIX" --sdk-manifest "$PIPELANG_PREFIX/share/pipelang-model/sdk-manifest.json" \
    --sdk-manifest-sha256 "$PIPELANG_SDK_SHA256" --link-sdk "$PIPELANG_LINK_SDK" \
    --link-sdk-sha256 "$PIPELANG_LINK_SDK_SHA256" --llc "$PIPELANG_LLC" --linker "${PIPELANG_LINKER:-/usr/bin/ld}" \
    --entry NativeHostProof.HostContract.Run --profile release --target linux-x64 \
    --output "$PIPESERVE_HOST_PROOF/HostContract"
timeout --kill-after=2s 10s "$PIPESERVE_HOST_PROOF/HostContract"
