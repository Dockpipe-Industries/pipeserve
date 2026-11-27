#!/bin/sh
set -eu
fixture=$1
proof=$2
mkdir "$proof"
cd "$proof"
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=PipeServeFixtureCA \
    -keyout ca.key -out ca.crt > ca.log 2>&1
printf 'subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n' > server.ext
openssl req -newkey rsa:2048 -nodes -subj /CN=localhost -keyout server.key -out server.csr > server.log 2>&1
openssl x509 -req -days 1 -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
    -extfile server.ext -out server.crt >> server.log 2>&1
printf 'extendedKeyUsage=clientAuth\n' > client.ext
for name in client denied; do
    openssl req -newkey rsa:2048 -nodes -subj "/CN=$name" -keyout "$name.key" -out "$name.csr" > "$name.log" 2>&1
    openssl x509 -req -days 1 -in "$name.csr" -CA ca.crt -CAkey ca.key -CAcreateserial \
        -extfile client.ext -out "$name.crt" >> "$name.log" 2>&1
done
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=UntrustedClient \
    -keyout untrusted.key -out untrusted.crt > untrusted.log 2>&1
openssl x509 -req -days -1 -in client.csr -CA ca.crt -CAkey ca.key -CAcreateserial -extfile client.ext -out expired.crt > expired.log 2>&1
"$fixture" --boundary "$proof/server.crt" "$proof/server.key" "$proof/ca.crt" > boundary.log 2>&1
"$fixture" --cancel-read "$proof/server.crt" "$proof/server.key" "$proof/ca.crt" > read-cancel.port 2> read-cancel.log &
read_fixture=$!
count=0
while [ ! -s read-cancel.port ]; do
    count=$((count + 1))
    test "$count" -lt 100
    sleep 0.05
done
read_port=$(cat read-cancel.port)
timeout 5 openssl s_client -connect "127.0.0.1:$read_port" -CAfile ca.crt -cert client.crt -key client.key \
    -quiet -ign_eof </dev/null > read-client.response 2> read-client.log || true
wait "$read_fixture"

fingerprint=$(openssl x509 -in client.crt -outform DER | sha256sum | cut -d' ' -f1)
"$fixture" "$proof/server.crt" "$proof/server.key" "$proof/ca.crt" "$fingerprint" > listener.port 2> listener.log &
listener=$!
trap 'kill "$listener" 2>/dev/null || true' EXIT HUP INT TERM
attempt=0
while [ ! -s listener.port ]; do
    attempt=$((attempt + 1))
    test "$attempt" -lt 100
    sleep 0.05
done
port=$(cat listener.port)
endpoint="https://127.0.0.1:$port/mcp"
status=$(curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --cert client.crt --key client.key \
    -H 'Content-Type: application/json' --data-binary '{"fixture":true}' -o allowed.body -w '%{http_code}' "$endpoint")
test "$status" = 200
test "$(cat allowed.body)" = '{"fixture":true}'
status=$(curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --cert denied.crt --key denied.key \
    --data-binary '{}' -o denied.body -w '%{http_code}' "$endpoint")
test "$status" = 403
if curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --data-binary '{}' "$endpoint" > absent.body 2> absent.log; then
    echo 'Client without certificate was accepted' >&2
    exit 1
fi
if curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --cert untrusted.crt --key untrusted.key \
    --data-binary '{}' "$endpoint" > untrusted.body 2> untrusted-request.log; then
    echo 'Untrusted client certificate was accepted' >&2
    exit 1
fi
printf 'POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\ncontent-length: 0\r\n\r\n' | \
    timeout 10 openssl s_client -connect "127.0.0.1:$port" -CAfile ca.crt -cert client.crt -key client.key \
        -quiet -ign_eof > duplicate.response 2> duplicate.log || true
rg -q '^HTTP/1.1 400 ' duplicate.response
{
    printf 'POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: 2\r\n\r\n\303'
    sleep 0.05
    printf '\251'
} | timeout 10 openssl s_client -connect "127.0.0.1:$port" -CAfile ca.crt -cert client.crt -key client.key \
        -quiet -ign_eof > utf8.response 2> utf8.log || true
rg -q '^HTTP/1.1 200 ' utf8.response
rg -q '^Content-Length: 2' utf8.response
rg -q 'é' utf8.response
if curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --cert expired.crt --key client.key \
    --data-binary '{}' "$endpoint" > expired.body 2> expired-request.log; then
    echo 'Expired client certificate was accepted' >&2
    exit 1
fi
# Malformed encrypted input and a peer that disconnects during a request must
# release their connection before the next valid request is admitted.
/bin/bash -c 'exec 3<>/dev/tcp/127.0.0.1/"$1"; printf "not a TLS record\n" >&3; exec 3>&-; exec 3<&-' fixture "$port"
printf 'POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 10\r\n\r\nx' | \
    timeout 1 openssl s_client -connect "127.0.0.1:$port" -CAfile ca.crt -cert client.crt -key client.key \
        -quiet > interrupted.response 2> interrupted.log || true
wire_request() {
    name=$1
    wire=$2
    expected=$3
    if printf '%b' "$wire" | timeout 10 openssl s_client -connect "127.0.0.1:$port" -CAfile ca.crt \
        -cert client.crt -key client.key -quiet -ign_eof > "$name.response" 2> "$name.log"; then
        printf '0\n' > "$name.exit"
    else
        printf '%s\n' "$?" > "$name.exit"
    fi
    rg -q "^HTTP/1.1 $expected " "$name.response"
}
for authority in 'bad host' 'user@host' '[xyz]' 'host:-1' 'host/path'; do
    wire_request "host-$(printf '%s' "$authority" | sha256sum | cut -c1-8)" \
        "POST /mcp HTTP/1.1\r\nHost: $authority\r\nContent-Length: 0\r\n\r\n" 400
done
for target in '/mcp#fragment' '/mcp%ZZ' '/mcp[' '/mcp\\x'; do
    wire_request "target-$(printf '%s' "$target" | sha256sum | cut -c1-8)" \
        "POST $target HTTP/1.1\r\nHost: local\r\nContent-Length: 0\r\n\r\n" 400
done
wire_request malformed-head 'HEAD /mcp HTTP/1.1\r\nHost: bad host\r\nContent-Length: 0\r\n\r\n' 400
test "$(sed '1,/^\r$/d' malformed-head.response | wc -c)" = 0
wire_request binary-body 'POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 1\r\n\r\n\377' 200
test "$(cat binary-body.exit)" = 0
test "$(tail -c 1 binary-body.response | od -An -tu1 | tr -d ' \n')" = 255
wire_request nul-body 'POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 1\r\n\r\n\000' 200
test "$(tail -c 1 nul-body.response | od -An -tu1 | tr -d ' \n')" = 0
started=$(date +%s)
wire_request partial-utf8-body 'POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 1\r\n\r\n\303' 200
finished=$(date +%s)
test "$((finished - started))" -lt 2
test "$(tail -c 1 partial-utf8-body.response | od -An -tu1 | tr -d ' \n')" = 195
for status in 204 304 205; do
    wire_request "status-$status" "POST /fixture/$status HTTP/1.1\r\nHost: local\r\nContent-Length: 7\r\n\r\npayload" "$status"
    test "$(sed '1,/^\r$/d' "status-$status.response" | wc -c)" = 0
    if [ "$status" = 205 ]; then
        rg -q '^Content-Length: 0' "status-$status.response"
    elif rg -q '^Content-Length:' "status-$status.response"; then
        echo 'No-content status emitted unsupported length' >&2
        exit 1
    fi
done
wire_request head-response 'HEAD /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 7\r\n\r\npayload' 200
test "$(sed '1,/^\r$/d' head-response.response | wc -c)" = 0
rg -q '^Content-Length: 7' head-response.response
wire_request application-allow 'POST /fixture/allow HTTP/1.1\r\nHost: local\r\nContent-Length: 0\r\n\r\n' 405
rg -q '^Allow: POST' application-allow.response

for index in 1 2 3; do
    curl --silent --show-error --max-time 10 --tlsv1.3 --tls-max 1.3 --cacert ca.crt --cert client.crt --key client.key \
        --data-binary "{\"concurrent\":$index}" -o "concurrent-$index.body" -w '%{http_code}' "$endpoint" > "concurrent-$index.status" &
    eval "client_$index=\$!"
done
wait "$client_1"
wait "$client_2"
wait "$client_3"
for index in 1 2 3; do
    test "$(cat "concurrent-$index.status")" = 200
    test "$(cat "concurrent-$index.body")" = "{\"concurrent\":$index}"
done
wait "$listener"
trap - EXIT HUP INT TERM
printf 'PipeServe TLS1.3 mTLS: granted200, denied403, absent/untrusted/expired refused, duplicate400, fragmented octets and binary NUL/ff/c3, malformedTLS/interruption cleanup, concurrent clients serialized200\n'
cat boundary.log
