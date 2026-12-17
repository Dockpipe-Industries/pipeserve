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
linker=${PIPELANG_LINKER:-/usr/bin/ld}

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

# Compile against source descriptors from the install prefix for every proof binary.
compile() {
    name=$1
    libraries=$2
    dependencies=$3
    dependency_digest=$4
    project=$5
    entry_module=${6:-NativeHttpClientProof}

    set --
    if [ "$name" = McpReplay ]; then
        set -- --resource-budget "$project/compiler-budget.json"
    fi

    "$PIPELANG_PREFIX/bin/pipelang" build \
        --project-root "$project" --project-entry "$name.pipe" --source-libraries "$libraries" \
        --sdk-prefix "$PIPELANG_PREFIX" --sdk-manifest "$PIPELANG_PREFIX/share/pipelang-model/sdk-manifest.json" \
        --sdk-manifest-sha256 "$PIPELANG_SDK_SHA256" --native-dependencies "$dependencies" \
        --native-dependencies-sha256 "$dependency_digest" --link-sdk "$PIPELANG_LINK_SDK" \
        --link-sdk-sha256 "$PIPELANG_LINK_SDK_SHA256" --llc "$PIPELANG_LLC" --linker "$linker" \
        --entry "$entry_module.$name.Run" --profile release --target linux-x64 \
        --output "$PIPESERVE_NATIVE_PROOF/$name" "$@"
}

if [ "${1:-replay}" = mcp-replay ]; then
    : "${PIPELANG_CRYPTO_LIBRARY:?Select the installed standalone crypto source library}"
    : "${PIPELANG_CRYPTO_LIBRARY_SHA256:?Pin the standalone crypto library descriptor}"
    : "${PIPELANG_CRYPTO_DEPENDENCIES:?Select the standalone crypto native dependency manifest}"
    : "${PIPELANG_CRYPTO_SHA256:?Pin the crypto native dependency manifest}"

    digest() { sha256sum "$1" | cut -d ' ' -f 1; }
    test "$(digest "$PIPELANG_TLS_DEPENDENCIES")" = "$PIPELANG_TLS_SHA256"
    test "$(digest "$PIPELANG_CRYPTO_DEPENDENCIES")" = "$PIPELANG_CRYPTO_SHA256"

    provider="$PIPESERVE_NATIVE_PROOF/provider"
    mkdir "$provider"
    for manifest in "$PIPELANG_TLS_DEPENDENCIES" "$PIPELANG_CRYPTO_DEPENDENCIES"; do
        jq -er '
            .archives[].path | if test("^[a-zA-Z0-9_.-]+[.]a$") then . else error("invalid archive path") end
        ' "$manifest" > "$provider/archives"
        while IFS= read -r archive; do
            test ! -e "$provider/$archive"
            cp "$(dirname "$manifest")/$archive" "$provider/$archive"
        done < "$provider/archives"
    done
    jq -es '
        if all(.[]; .abi == "pipelang.native-dependency.v1" and .target == "linux-x64") then
            .[0] + {
                archives: (.[0].archives + .[1].archives),
                nonblocking_operations: ([.[] | .nonblocking_operations // []] | add | unique)
            }
        else
            error("incompatible replay provider manifests")
        end
    ' "$PIPELANG_TLS_DEPENDENCIES" "$PIPELANG_CRYPTO_DEPENDENCIES" > "$provider/native.json"

    replay_references="$PIPESERVE_NATIVE_PROOF/replay-references.json"
    json_library=$(CDPATH='' cd -- "$root/../native-mcp-json" && pwd)
    jq --arg sdk "$PIPELANG_SDK_SHA256" --arg crypto "$PIPELANG_CRYPTO_LIBRARY" \
        --arg crypto_pin "$PIPELANG_CRYPTO_LIBRARY_SHA256" --arg json "$json_library" \
        --arg json_pin "$(digest "$json_library/library.json")" '
        .libraries += [
            {root: $crypto, descriptor: "library.json", sha256: $crypto_pin},
            {root: $json, descriptor: "library.json", sha256: $json_pin}
        ]
    ' "$references" > "$replay_references"

    replay_project=$(CDPATH='' cd -- "$root/../native-mcp-replay" && pwd)

    for name in CatalogPeer BrowserPeer; do
        compile "$name" "$references" "$PIPELANG_TLS_DEPENDENCIES" "$PIPELANG_TLS_SHA256" "$root"
    done
    replay_provider_pin="$(digest "$provider/native.json")"
    compile McpReplay "$replay_references" "$provider/native.json" "$replay_provider_pin" \
        "$replay_project" PipeServe.McpReplay
    fixture_project=$(CDPATH='' cd -- "$root/../native-mcp-fixture" && pwd)
    compile McpFixture "$replay_references" "$provider/native.json" "$replay_provider_pin" \
        "$fixture_project" PipeServe.McpFixture
    compile FixtureRegistry "$replay_references" "$provider/native.json" "$replay_provider_pin" \
        "$fixture_project" PipeServe.McpRegistry
    compile FixtureCli "$replay_references" "$provider/native.json" "$replay_provider_pin" \
        "$fixture_project" PipeServe.McpCli
    exit 0
fi

case "${1:-replay}" in
    contract) fixtures='ClientContract ClientPeer McpSmoke CancelledClient WireRequest StreamingPeer' ;;
    replay) fixtures='ClientContract ClientPeer McpSmoke CancelledClient WireRequest StreamingPeer BrowserPeer CatalogPeer' ;;
    *) echo 'Select contract, replay, or mcp-replay' >&2; exit 2 ;;
esac

for name in $fixtures; do
    compile "$name" "$references" "$PIPELANG_TLS_DEPENDENCIES" "$PIPELANG_TLS_SHA256" "$root"
done

if [ "${1:-replay}" = contract ]; then
    exit 0
fi

: "${PIPELANG_CRYPTO_LIBRARY:?Select the installed standalone crypto source library}"
: "${PIPELANG_CRYPTO_LIBRARY_SHA256:?Pin the standalone crypto library descriptor}"
: "${PIPELANG_CRYPTO_DEPENDENCIES:?Select the standalone crypto native dependency manifest}"
: "${PIPELANG_CRYPTO_SHA256:?Pin the crypto native dependency manifest}"

descriptor_project=$(CDPATH='' cd -- "$root/../native-mcp-descriptors" && pwd)
descriptor_references="$PIPESERVE_NATIVE_PROOF/descriptor-references.json"

jq -n --arg sdk "$PIPELANG_SDK_SHA256" \
    --arg crypto "$PIPELANG_CRYPTO_LIBRARY" --arg crypto_pin "$PIPELANG_CRYPTO_LIBRARY_SHA256" '
    {
        protocol: "pipelang.source-library-references.v1",
        libraries: [
            {sdk_library: "PipeLang.Native", sdk_manifest_sha256: $sdk},
            {sdk_library: "PipeLang.Json", sdk_manifest_sha256: $sdk},
            {root: $crypto, descriptor: "library.json", sha256: $crypto_pin}
        ]
    }' > "$descriptor_references"
compile McpDescriptors "$descriptor_references" "$PIPELANG_CRYPTO_DEPENDENCIES" "$PIPELANG_CRYPTO_SHA256" \
    "$descriptor_project"
