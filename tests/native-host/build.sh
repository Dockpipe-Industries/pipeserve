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

mode=${1:-dispatch}
case "$mode" in
    dispatch)
        fixture=HostContract
        module=NativeHostProof
        set --
        ;;
    wire)
        : "${PIPELANG_TLS_DEPENDENCIES:?Select the installed TLS provider manifest}"
        : "${PIPELANG_TLS_SHA256:?Pin the TLS provider manifest}"
        fixture=WireHost
        module=NativeHostWire
        set -- --native-dependencies "$PIPELANG_TLS_DEPENDENCIES" --native-dependencies-sha256 "$PIPELANG_TLS_SHA256"
        ;;
    *) echo 'Select dispatch or wire' >&2; exit 2 ;;
esac

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
mkdir "$PIPESERVE_HOST_PROOF"
references="$PIPESERVE_HOST_PROOF/references.json"
jq -n --arg mode "$mode" --arg sdk "$PIPELANG_SDK_SHA256" \
    --arg host "$PIPESERVE_PREFIX/share/pipeserve/host" --arg host_pin "$PIPESERVE_HOST_SHA256" '
    {
        protocol: "pipelang.source-library-references.v1",
        libraries: (
            ((if $mode == "wire" then ["PipeLang.Native", "PipeLang.Networking", "PipeLang.Tls"]
              else ["PipeLang.Native"] end) | map({sdk_library: ., sdk_manifest_sha256: $sdk})) +
            [{root: $host, descriptor: "library.json", sha256: $host_pin}]
        )
    }' > "$references"

build_fixture() {
    entry=$1
    shift
    "$PIPELANG_PREFIX/bin/pipelang" build \
        --project-root "$project" --project-entry "$entry.pipe" --source-libraries "$references" \
        --sdk-prefix "$PIPELANG_PREFIX" --sdk-manifest "$PIPELANG_PREFIX/share/pipelang-model/sdk-manifest.json" \
        --sdk-manifest-sha256 "$PIPELANG_SDK_SHA256" --link-sdk "$PIPELANG_LINK_SDK" \
        --link-sdk-sha256 "$PIPELANG_LINK_SDK_SHA256" --llc "$PIPELANG_LLC" --linker "${PIPELANG_LINKER:-/usr/bin/ld}" \
        --entry "$module.$entry.Run" --profile release --target linux-x64 \
        --output "$PIPESERVE_HOST_PROOF/$entry" "$@"
}

build_fixture "$fixture" "$@"
if [ "$mode" = dispatch ]; then
    timeout --kill-after=2s 10s "$PIPESERVE_HOST_PROOF/HostContract"
else
    build_fixture HybridPeer "$@"
fi
