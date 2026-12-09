#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

: "${PIPESERVE_NATIVE_PROOF:?Select the compiled native test directory}"
scratch=$(mktemp -d)
server=

cleanup() {
    if [ -n "$server" ]; then
        kill "$server" 2>/dev/null || true
        wait "$server" 2>/dev/null || true
    fi
    rm -rf -- "$scratch"
}
trap cleanup EXIT

maximum=10485760
expected=$(head -c "$maximum" /dev/zero | sha256sum | cut -d ' ' -f 1)

for mode in length chunked close over; do
    directory="$scratch/$mode"
    mkdir "$directory"
    touch "$directory/request.body" "$directory/request.headers"

    "$PIPESERVE_NATIVE_PROOF/StreamingPeer" "$mode" "$directory/ready" \
        > "$directory/peer.stdout" 2> "$directory/peer.stderr" &
    server=$!
    attempt=0

    until [ -s "$directory/ready" ]; do
        if [ "$attempt" -eq 100 ] || ! kill -0 "$server" 2>/dev/null; then
            cat "$directory/peer.stderr" >&2
            exit 1
        fi
        attempt=$((attempt + 1))
        sleep 0.02
    done

    # The completion marker is written only after the sink finishes a successful stream.
    if status=$("$PIPESERVE_NATIVE_PROOF/WireRequest" GET "$(cat "$directory/ready")" / stream "$directory" "" "" "" \
            2> "$directory/client.stderr"); then
        test "$mode" != over
        test "$status" = 200
        parts=$(cat "$directory/response.parts")
        test "$parts" -ge 160 && test "$parts" -le 320
        total=0
        index=0
        while [ "$index" -lt "$parts" ]; do
            size=$(wc -c < "$directory/response.body.$index")
            test "$size" -gt 0 && test "$size" -le 65536
            total=$((total + size))
            index=$((index + 1))
        done
        test "$total" -eq "$maximum"
        actual=$(
            index=0
            while [ "$index" -lt "$parts" ]; do
                cat "$directory/response.body.$index"
                index=$((index + 1))
            done | sha256sum | cut -d ' ' -f 1
        )
        test "$actual" = "$expected"
    else
        if [ "$mode" != over ] || [ "$(cat "$directory/client.stderr")" != http.response_body_limit ]; then
            cat "$directory/client.stderr" >&2
            exit 1
        fi
        test ! -e "$directory/response.parts"
    fi

    if ! wait "$server"; then
        cat "$directory/peer.stderr" >&2
        exit 1
    fi
    server=
    echo "Native HTTP streaming fixture passed ($mode)"
done
