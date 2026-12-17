#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${DOCKPIPE_MCP_RUNTIME_BIN:?Select the pinned REST runtime}"
: "${DOCKPIPE_MCP_HOST_BIN:?Select the pinned direct MCP adapter}"
: "${PIPESERVE_NATIVE_PROOF:?Select the compiled native test directory}"

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

credentials="$scratch/credentials"
mkdir -m 700 "$credentials"

(
    cd "$credentials"
    umask 077
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
        -subj /CN=PipeServeFixture -keyout ca.key -out ca.crt
    printf '%s\n' 'subjectAltName=IP:127.0.0.1' 'extendedKeyUsage=serverAuth' > server.ext
    printf '%s\n' 'extendedKeyUsage=clientAuth' > client.ext
    for identity in server client; do
        openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
            -subj "/CN=$identity" -keyout "$identity.key" -out "$identity.csr"
        openssl x509 -req -in "$identity.csr" -CA ca.crt -CAkey ca.key -CAcreateserial \
            -days 1 -extfile "$identity.ext" -out "$identity.crt"
    done

    openssl x509 -in client.crt -outform DER -out client.der
    sha256sum client.der | cut -d ' ' -f 1 > client.sha256
)

# Reuse the fixture identities while switching the client and adapter scenario.
smoke() {
    (
        umask 077
        for role in caller operator; do
            value=$(openssl rand -hex 32)
            printf '%s' "$value" > "$credentials/$role.token"
        done
    )

    result=$("$PIPESERVE_NATIVE_PROOF/McpSmoke" \
        "$DOCKPIPE_MCP_RUNTIME_BIN" "$DOCKPIPE_MCP_HOST_BIN" "$scratch" "$credentials" "$@")
    test "$result" = 0
}

smoke
printf '%s\n' 'Native PipeLang direct MCP smoke passed'

if [ -n "${DOCKPIPE_MCP_WORKFLOW_WORKDIR:-}" ]; then
    store=${DOCKPIPE_GLOBAL_ROOT:-${XDG_DATA_HOME:-"$HOME/.local/share"}/dockpipe}
    store=$(realpath -m -- "$store")
    workdir=$(realpath -e -- "$DOCKPIPE_MCP_WORKFLOW_WORKDIR")
    test -d "$workdir"
    smoke "$workdir" "$store"
    printf '%s\n' 'Native PipeLang installed MCP smoke passed'
fi
