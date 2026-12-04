// SPDX-License-Identifier: Apache-2.0
#include <HttpClient.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
using pipelang::model::ByteBuffer;
using pipelang::model::CancellationSource;
using pipeserve::ClientRequest;
using pipeserve::HttpClient;

namespace {

void require(bool condition, std::string_view description) {
    if (!condition)
        throw std::runtime_error(std::string(description));
}

ByteBuffer readPem(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "read fixture PEM");
    return ByteBuffer::FromUtf8(std::string(std::istreambuf_iterator<char>(input), {}));
}

void verify(const std::string& http, const std::string& https, const std::string& wrongIp,
            const std::string& stalledTls, const std::string& tls12, const std::string& hybrid,
            const std::filesystem::path& fixture) {
    HttpClient client;
    ClientRequest request{};
    request.origin = http;
    request.target = "/missing";
    auto missing = client.Send(request, {});
    require(missing.is_success() && missing.value().status == 404, "404 is a complete HTTP response");

    const std::size_t descriptors = std::distance(std::filesystem::directory_iterator("/proc/self/fd"),
                                                  std::filesystem::directory_iterator{});

    request.target = "/redirect";
    auto redirect = client.Send(request, {});
    require(redirect.is_success() && redirect.value().status == 302, "redirect returned to caller");

    auto emptyBody = request;
    emptyBody.maxResponseBytes = 0;
    const auto empty = client.Send(emptyBody, {});
    require(empty.is_success() && empty.value().body.length() == 0, "zero cap admits an empty response");

    request.target = "/echo";
    request.method = "POST";
    request.headers.add({"Authorization", ByteBuffer::FromUtf8("Bearer synthetic-fixture")});
    request.headers.add({"Content-Type", ByteBuffer::FromUtf8("application/octet-stream")});
    request.headers.add({"Mcp-Session-Id", ByteBuffer::FromUtf8("session-value")});
    request.headers.add({"MCP-Protocol-Version", ByteBuffer::FromUtf8("2025-11-25")});
    request.body = ByteBuffer({0x00, 0xff, 0xc3});
    request.maxRequestBytes = 3;
    request.maxResponseBytes = 3;
    const auto echo = client.Send(request, {});
    require(echo.is_success() && echo.value().status == 200 && echo.value().body == request.body,
            "bounded binary request and chunked response");
    std::size_t repeated = 0;
    for (const auto& header : echo.value().headers.values()) {
        require(header.name != "interim" && header.name != "trailer-value", "only final response headers");
        if (header.name == "repeated")
            ++repeated;
    }
    require(repeated == 2, "repeated headers preserved");

    auto invalid = request;
    invalid.maxRequestBytes = 2;
    require(client.Send(invalid, {}).error() == "http.request_body_limit", "request body cap");
    invalid = request;
    invalid.maxResponseBytes = 2;
    require(client.Send(invalid, {}).error() == "http.response_body_limit", "response body cap");
    invalid = request;
    invalid.headers.add({"Mcp-Session-Id", ByteBuffer::FromUtf8("line\r\ninjection: x")});
    require(client.Send(invalid, {}).error() == "http.invalid_header", "reject header injection");
    invalid = request;
    invalid.origin = http + "@127.0.0.1:80";
    require(client.Send(invalid, {}).error() == "http.invalid_request", "reject non-origin URL");
    invalid.origin = "http://localhost:80";
    require(client.Send(invalid, {}).error() == "http.invalid_request", "reject host names");
    invalid = request;
    invalid.target = "/large-header";
    require(client.Send(invalid, {}).error() == "http.response_header_limit", "response header cap");

    ClientRequest secure{};
    secure.origin = https;
    secure.target = "/identity";
    secure.tls.authorityPem = readPem(fixture / "ca.crt");
    auto noIdentity = client.Send(secure, {});
    require(noIdentity.is_failure() && noIdentity.error() == "http.tls_handshake",
            std::string("missing client certificate fails TLS, got ") + noIdentity.error());

    secure.tls.certificatePem = readPem(fixture / "client.crt");
    secure.tls.privateKeyPem = readPem(fixture / "client.key");
    auto identity = client.Send(secure, {});
    require(identity.is_success() && identity.value().status == 200, "verified mTLS request");

    auto wrongAuthority = secure;
    wrongAuthority.tls.authorityPem = readPem(fixture / "untrusted.crt");
    require(client.Send(wrongAuthority, {}).error() == "http.tls_peer_verification", "reject untrusted CA");
    auto wrongSan = secure;
    wrongSan.origin = wrongIp;
    require(client.Send(wrongSan, {}).error() == "http.tls_peer_verification", "verify IP subjectAltName");
    auto mismatched = secure;
    mismatched.tls.privateKeyPem = readPem(fixture / "server.key");
    auto wrongKey = client.Send(mismatched, {});
    require(wrongKey.is_failure() && wrongKey.error() == "http.invalid_tls_configuration",
            std::string("reject mismatched key, got ") + wrongKey.error());

    auto compatible = secure;
    compatible.origin = tls12;
    require(client.Send(compatible, {}).is_success(), "ordinary policy retains TLS 1.2 interoperability");

    auto postQuantum = secure;
    postQuantum.tls.requireHybridKeyExchange = true;
    const auto classicalOnly = client.Send(postQuantum, {});
    require(classicalOnly.is_failure(), "required hybrid exchange rejects TLS 1.3 without a shared hybrid group");
    if (hybrid.empty()) {
        require(classicalOnly.error() == "http.hybrid_key_exchange_unavailable" ||
                classicalOnly.error() == "http.tls_handshake", "unavailable hybrid group fails closed");
    } else {
        require(classicalOnly.error() == "http.tls_handshake", "classical-only peer fails the hybrid handshake");
        postQuantum.origin = tls12;
        const auto legacyPeer = client.Send(postQuantum, {});
        require(legacyPeer.is_failure() && legacyPeer.error() == "http.tls_handshake",
                "required hybrid exchange rejects a TLS 1.2-only peer");

        postQuantum.origin = hybrid;
        postQuantum.target = "/hybrid-response.txt";
        const auto negotiated = client.Send(postQuantum, {});
        require(negotiated.is_success() && negotiated.value().status == 200 &&
                negotiated.value().body.decodeUtf8() == "hybrid fixture",
                std::string("hybrid-only TLS 1.3 mTLS exchange, got ") + negotiated.error());
        std::cout << "TLS 1.3 mTLS with X25519MLKEM768 passed\n";
    }

    ClientRequest stall{};
    stall.origin = http;
    stall.target = "/timeout";
    stall.timeoutMilliseconds = 150;
    auto started = std::chrono::steady_clock::now();
    auto timeout = client.Send(stall, {});
    require(timeout.is_failure() && timeout.error() == "http.timeout", "distinct timeout");
    require(std::chrono::steady_clock::now() - started < 750ms, "bounded timeout");

    auto stalledHandshake = secure;
    stalledHandshake.origin = stalledTls;
    stalledHandshake.timeoutMilliseconds = 150;
    started = std::chrono::steady_clock::now();
    auto handshakeTimeout = client.Send(stalledHandshake, {});
    require(handshakeTimeout.is_failure() && handshakeTimeout.error() == "http.timeout", "TLS handshake shares the deadline");
    require(std::chrono::steady_clock::now() - started < 750ms, "bounded TLS handshake timeout");

    stall.target = "/cancel";
    stall.timeoutMilliseconds = 5000;
    CancellationSource cancellation;
    bool observedRequest = false;
    auto cancelling = std::jthread([&] {
        const auto waitUntil = std::chrono::steady_clock::now() + 2s;
        while (!std::filesystem::exists(fixture / "cancel-arrived") &&
               std::chrono::steady_clock::now() < waitUntil)
            std::this_thread::sleep_for(5ms);
        observedRequest = std::filesystem::exists(fixture / "cancel-arrived");
        cancellation.cancel();
    });
    started = std::chrono::steady_clock::now();
    auto cancelled = client.Send(stall, cancellation.token());
    cancelling.join();
    require(observedRequest && cancelled.is_cancelled() && cancelled.error() == "http.cancelled",
            "cancel after the request reaches the server");
    require(std::chrono::steady_clock::now() - started < 750ms, "bounded cancellation");
    require(client.Send(stall, cancellation.token()).is_cancelled(), "pre-cancellation");

    for (const auto* marker : {"timeout-closed", "handshake-closed", "cancel-closed"}) {
        const auto waitUntil = std::chrono::steady_clock::now() + 750ms;
        while (!std::filesystem::exists(fixture / marker) && std::chrono::steady_clock::now() < waitUntil)
            std::this_thread::sleep_for(5ms);
        require(std::filesystem::exists(fixture / marker), "peer observed connection release");
    }
    require(client.Send(secure, {}).is_success(), "client recovers after timeout and cancellation");
    require(std::distance(std::filesystem::directory_iterator("/proc/self/fd"),
                          std::filesystem::directory_iterator{}) == static_cast<std::ptrdiff_t>(descriptors),
            "no retained sockets or poll descriptors");
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 8)
        return 2;
    try {
        verify(argv[1], argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
        std::cout << "HTTP and mTLS client contracts passed\n";
        return 0;
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
