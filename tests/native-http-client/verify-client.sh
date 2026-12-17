#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${PIPESERVE_NATIVE_PROOF:?Select the compiled native test directory}"
: "${PIPE_SERVE_TEST_OPENSSL:=openssl}"
PIPESERVE_NATIVE_PROOF=$(CDPATH= cd -- "$PIPESERVE_NATIVE_PROOF" && pwd -P)
scratch=$(mktemp -d)
peer=
client=

cleanup() {
    for child in "$client" "$peer"; do
        if [ -n "$child" ]; then
            kill "$child" 2>/dev/null || true
            wait "$child" 2>/dev/null || true
        fi
    done
    rm -rf -- "$scratch"
}
trap cleanup EXIT

umask 077
root="$scratch/credentials"
mkdir "$root"

create_identity() {
    identity=$1
    "$PIPE_SERVE_TEST_OPENSSL" req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
        -subj "/CN=$identity" -keyout "$identity.key" -out "$identity.csr" || return
    "$PIPE_SERVE_TEST_OPENSSL" x509 -req -in "$identity.csr" -CA ca.crt -CAkey ca.key -CAcreateserial \
        -days 1 -extfile "$identity.ext" -out "$identity.crt"
}

(
    cd "$root"
    for authority in ca untrusted; do
        "$PIPE_SERVE_TEST_OPENSSL" req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
            -subj "/CN=$authority" -keyout "$authority.key" -out "$authority.crt" || exit 1
    done
    printf '%s\n' 'subjectAltName=IP:127.0.0.1' 'extendedKeyUsage=serverAuth' > server.ext
    printf '%s\n' 'subjectAltName=DNS:localhost' 'extendedKeyUsage=serverAuth' > wrong-ip.ext
    printf '%s\n' 'extendedKeyUsage=clientAuth' > client.ext
    create_identity server || exit 1
    create_identity wrong-ip || exit 1
    create_identity client || exit 1
    printf 'hybrid fixture' > hybrid-response.txt
) > "$scratch/credentials.log" 2>&1 || { cat "$scratch/credentials.log" >&2; exit 1; }

export http_proxy=http://127.0.0.1:1 https_proxy=http://127.0.0.1:1 NO_PROXY= no_proxy=
# Error messages may contain both strings that the old smoke assertions searched for.
smoke="$PIPESERVE_NATIVE_PROOF/McpSmoke"
initialized=$(jq -cn '{jsonrpc:"2.0", id:1, result:{protocolVersion:"2025-11-25"}}')
discovery=$(jq -cn '{jsonrpc:"2.0", id:2, result:{tools:[]}}')
failure=$(jq -cn '{jsonrpc:"2.0", id:1, error:{code:-32603, message:"2025-11-25", data:{tools:[]}}}')
test "$("$smoke" check-responses "$initialized" "$discovery")" = 0
if "$smoke" check-responses "$failure" "$discovery" 2>"$scratch/initialize.err"; then
    exit 1
fi
grep -Fxq 'MCP returned a JSON-RPC error' "$scratch/initialize.err"

failed_page=$(printf '%s' "$failure" | jq -c '.id = 2')
if "$smoke" check-responses "$initialized" "$failed_page" 2>"$scratch/discovery.err"; then
    exit 1
fi
grep -Fxq 'MCP returned a JSON-RPC error' "$scratch/discovery.err"

binary="$PIPESERVE_NATIVE_PROOF/ClientContract"

run_contract() {
    result=$(timeout --kill-after=1s 8s "$binary" "$@")
    test "$result" = "$expected"
}

finish_peer() {
    if ! wait "$peer"; then
        cat "$case_directory/peer.err" >&2
        exit 1
    fi
    peer=
}

# Each peer binds its own port and publishes readiness before the client connects.
start_plain() {
    case_directory="$scratch/${2:-$1}"
    mkdir "$case_directory"
    "$PIPESERVE_NATIVE_PROOF/ClientPeer" "$1" "$case_directory" >"$case_directory/peer.out" 2>"$case_directory/peer.err" &
    peer=$!
    retries=0
    until [ -s "$case_directory/port" ]; do
        if [ "$retries" -ge 100 ] || ! kill -0 "$peer" 2>/dev/null; then
            cat "$case_directory/peer.err" >&2
            exit 1
        fi
        sleep 0.02
        retries=$((retries + 1))
    done
    port=$(cat "$case_directory/port")
}
plain_case() {
    mode=$1
    action=$2
    expected=$3
    start_plain "$mode" "$action"
    run_contract "$action" "http://127.0.0.1:$port" "/$mode"
    finish_peer
}
plain_case missing plain 404
plain_case bad-reason bad-reason 0
plain_case reset-empty reset-empty 205
plain_case reset-truncated reset-truncated 0
plain_case reset-body reset-body 0
plain_case redirect empty 302
plain_case echo echo 200
plain_case echo limit 0
plain_case large-header large-header 0
expected=0
run_contract buffer-limit http://127.0.0.1:1 /
run_contract request-limit http://127.0.0.1:1 /echo
run_contract invalid-header http://127.0.0.1:1 /echo
run_contract invalid-origin 'http://127.0.0.1:80@127.0.0.1:80' /
run_contract invalid-origin http://localhost:80 /
start_plain timeout
test "$(timeout 0.75s "$binary" timeout "http://127.0.0.1:$port" /timeout)" = 0
finish_peer
test -f "$case_directory/closed"
start_plain handshake
test "$(timeout 0.75s "$binary" handshake-timeout "https://127.0.0.1:$port" / \
    "$root/ca.crt" "$root/client.crt" "$root/client.key")" = 0
finish_peer
test -f "$case_directory/closed"

start_plain cancel
printf 'http://127.0.0.1:%s' "$port" > "$case_directory/origin"
mkfifo "$case_directory/cancellation"
exec 3<>"$case_directory/cancellation"
(
    cd "$case_directory"
    exec "$PIPESERVE_NATIVE_PROOF/CancelledClient" --cancel-body-on-readable-fd=3
) > "$case_directory/client.out" 2> "$case_directory/client.err" &
client=$!
retries=0
until [ -f "$case_directory/arrived" ]; do
    if [ "$retries" -ge 100 ] || ! kill -0 "$client" 2>/dev/null; then
        cat "$case_directory/client.err" >&2
        exit 1
    fi
    sleep 0.02
    retries=$((retries + 1))
done
printf x >&3
exec 3>&-
timeout 0.75s sh -c 'until [ -s "$1" ]; do sleep 0.01; done' sh "$case_directory/client.out"
if ! wait "$client"; then
    cat "$case_directory/client.err" >&2
    exit 1
fi
client=
test "$(cat "$case_directory/client.out")" = 0
finish_peer
test -f "$case_directory/closed"

start_tls() {
    scenario=$1
    identity=$2
    shift 2
    case_directory="$scratch/$scenario"
    mkdir "$case_directory"
    (
        cd "$root"
        exec "$PIPE_SERVE_TEST_OPENSSL" s_server -accept 127.0.0.1:0 \
            -cert "$identity.crt" -key "$identity.key" -CAfile ca.crt \
            -Verify 1 -verify_return_error -WWW "$@"
    ) >"$case_directory/peer.out" 2>"$case_directory/peer.err" &
    peer=$!
    retries=0
    port=
    while [ -z "$port" ]; do
        if [ "$retries" -ge 100 ] || ! kill -0 "$peer" 2>/dev/null; then
            cat "$case_directory/peer.err" >&2
            exit 1
        fi
        port=$(sed -n 's/^ACCEPT 127\.0\.0\.1:\([0-9][0-9]*\)$/\1/p' "$case_directory/peer.out")
        retries=$((retries + 1))
        sleep 0.02
    done
}
stop_tls() {
    kill "$peer"
    wait "$peer" 2>/dev/null || true
    peer=
}
secure() {
    run_contract "$1" "https://127.0.0.1:$port" /hybrid-response.txt "$2" "$root/client.crt" "$3"
}

start_tls classical server -tls1_3 -groups P-256
expected=0
run_contract missing-certificate "https://127.0.0.1:$port" /hybrid-response.txt "$root/ca.crt"
secure untrusted "$root/untrusted.crt" "$root/client.key"
secure mismatched-key "$root/ca.crt" "$root/server.key"
secure downgrade "$root/ca.crt" "$root/client.key"
expected=200
secure identity "$root/ca.crt" "$root/client.key"
stop_tls

start_tls wrong-ip wrong-ip -tls1_3 -groups P-256
expected=0
secure untrusted "$root/ca.crt" "$root/client.key"
stop_tls

start_tls tls12 server -tls1_2
expected=200
secure identity "$root/ca.crt" "$root/client.key"
expected=0
secure downgrade "$root/ca.crt" "$root/client.key"
stop_tls

if [ "${PIPE_SERVE_TEST_HYBRID:-0}" = 1 ]; then
    start_tls hybrid server -tls1_3 -groups X25519MLKEM768
    expected=200
    secure hybrid "$root/ca.crt" "$root/client.key"
    stop_tls
fi

printf '%s\n' 'Native HTTP and mTLS client contracts passed'
