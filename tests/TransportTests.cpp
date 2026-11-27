// SPDX-License-Identifier: Apache-2.0
#include "PipeServe.hpp"
#include <chrono>
#include <deque>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

using namespace pipelang::model;
using namespace pipeserve;

namespace {
void require(bool condition, const std::string& detail) {
    if (!condition)
        throw std::runtime_error(detail);
}

class MemoryTransport final : public ITlsTransport {
public:
    std::string fingerprint = std::string(64, 'a');
    std::deque<ByteBuffer> chunks;
    ByteBuffer written;
    int closes = 0;
    int reads = 0;
    bool ignoreReadLimit = false;

    Result<AcceptedConnection> Accept(CancellationToken cancellation) override {
        if (cancellation.is_cancelled())
            return Result<AcceptedConnection>::Cancelled("cancelled");
        return Result<AcceptedConnection>::Success(AcceptedConnection{7, fingerprint});
    }

    Result<ByteBuffer> Read(std::int64_t connection, std::int64_t maxReadBytes, CancellationToken cancellation) override {
        require(connection == 7 && maxReadBytes > 0 && maxReadBytes <= 4096, "invalid bounded read");
        ++reads;
        if (cancellation.is_cancelled())
            return Result<ByteBuffer>::Cancelled("cancelled");
        if (chunks.empty())
            return Result<ByteBuffer>::Failure("end of stream");
        auto next = std::move(chunks.front());
        chunks.pop_front();
        if (!ignoreReadLimit && next.length() > maxReadBytes) {
            chunks.push_front(next.slice(maxReadBytes, next.length() - maxReadBytes));
            next = next.slice(0, maxReadBytes);
        }
        return Result<ByteBuffer>::Success(std::move(next));
    }

    Result<std::int64_t> Write(std::int64_t connection, ByteBuffer bytes, CancellationToken) override {
        require(connection == 7, "wrong connection identity");
        const auto count = bytes.length();
        written.append(std::move(bytes));
        return Result<std::int64_t>::Success(count);
    }

    Result<void> Close(std::int64_t connection) override {
        require(connection == 7, "wrong close identity");
        ++closes;
        return Result<void>::Success();
    }
};

class Application final : public IHttpApplication {
public:
    int calls = 0;
    HttpRequest seen;

    Result<HttpResponse> Handle(HttpRequest request) override {
        ++calls;
        seen = request;
        return Result<HttpResponse>::Success(HttpResponse{200, "application/octet-stream", request.body});
    }
};

Result<std::int64_t> finish(Server& server, Task<Result<std::int64_t>> task) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!task.completed() && std::chrono::steady_clock::now() < deadline) {
        server.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(task.completed(), "model task deadline exceeded");
    return task.result();
}

List<std::string> allowed() {
    auto result = List<std::string>::Empty();
    result.add(std::string(64, 'a'));
    return result;
}

void protocol() {
    auto transport = std::make_shared<MemoryTransport>();
    auto app = std::make_shared<Application>();
    Server server(transport, app, allowed());
    const std::string valid = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\n";
    auto parsed = server.ParseHead(valid, std::string(64, 'a'));
    require(parsed.is_success(), "valid headers refused: " + parsed.error());
    require(parsed.value().contentLength == 4, "byte content length lost");
    require(parsed.value().request.headers.at("host") == "localhost", "ASCII header normalization failed");
    for (const auto& host : {"localhost", "localhost:443", "host:", "127.0.0.1", "[::1]", "[2001:db8::1]:8443",
                             "[2001:db8:0:1:2:3:4:5]", "[::ffff:192.0.2.1]", "[v1.a:b]", "a,b", "host%41"}) {
        auto result = server.ParseHead(std::string("POST /mcp HTTP/1.1\r\nHost: ") + host + "\r\n", "peer");
        require(result.is_success(), std::string("valid authority refused: ") + host + ": " + result.error());
    }
    for (const auto& host : {"bad host", "user@host", "[xyz]", "host:-1", "host/path", "[::1", "::1", "host%ZZ",
                             "[1:2:3:4:5:6:7:8:9]", "[1::2::3]", "[:::]", "[::ffff:192.00.2.1]", "[v.a]"}) {
        require(server.ParseHead(std::string("POST /mcp HTTP/1.1\r\nHost: ") + host + "\r\n", "peer").is_failure(),
                std::string("invalid authority accepted: ") + host);
    }
    for (const auto& target : {"/", "/mcp?name=a/b?c", "/a%20b", "/x:@;=+$,~"}) {
        require(server.ParseHead(std::string("GET ") + target + " HTTP/1.1\r\nHost: local\r\n", "peer").is_success(),
                std::string("valid target refused: ") + target);
    }
    for (const auto& target : {"/mcp#fragment", "/mcp%ZZ", "/mcp[", "/mcp\\x", "/%", "/%2"}) {
        require(server.ParseHead(std::string("GET ") + target + " HTTP/1.1\r\nHost: local\r\n", "peer").is_failure(),
                std::string("invalid target accepted: ") + target);
    }
    for (const auto& head : {
        std::string("POST /mcp HTTP/1.1\r\n"), valid + "host: duplicate\r\n", valid + "Content-Length: 4\r\n",
        valid + "Transfer-Encoding: chunked\r\n", valid + "Expect: 100-continue\r\n", valid + " Bad: fold\r\n",
        valid + "Bad : name\r\n", std::string("POST /mcp HTTP/1.0\r\nHost: local\r\n"),
        std::string("POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: -1\r\n"),
        std::string("POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 16385\r\n"),
        std::string("POST /mcp HTTP/1.1\r\nHost: local\r\nX: caf\xc3\xa9\r\n"), std::string(1025, 'x'),
    }) {
        require(server.ParseHead(head, "peer").is_failure(), "malformed headers accepted");
    }
    const std::string longHead = "POST /mcp HTTP/1.1\r\nHost: local\r\nX: " + std::string(970, 'a') + "\r\n";
    require(server.ParseHead(longHead, "peer").is_success(), "admitted header ceiling exhausted runtime budget");
    std::string manyHeaders = "POST /mcp HTTP/1.1\r\nHost: local\r\n";
    for (int index = 0; index < 60; ++index)
        manyHeaders += "X-" + std::to_string(index) + ": value\r\n";
    require(server.ParseHead(manyHeaders, "peer").is_success(), "many bounded headers exhausted source budget");
}

void responses() {
    auto transport = std::make_shared<MemoryTransport>();
    auto app = std::make_shared<Application>();
    Server server(transport, app, allowed());
    const auto body = ByteBuffer::FromUtf8("payload");
    auto encoded = server.Serialize(HttpResponse{200, "application/json", ByteBuffer::FromUtf8("\xc3\xa9")});
    require(encoded.is_success() && encoded.value().decodeUtf8().find("Content-Length: 2\r\n") != std::string::npos,
            "response counts characters rather than octets");
    for (const auto status : {204, 304, 205}) {
        const auto result = server.Serialize(HttpResponse{status, "application/json", body});
        require(result.is_success(), "no-content serialization failed");
        const auto wire = result.value().decodeUtf8();
        require(wire.ends_with("\r\n\r\n"), "no-content response emitted a body");
        if (status == 205)
            require(wire.find("Content-Length: 0\r\n") != std::string::npos, "205 did not frame zero content");
        else
            require(wire.find("Content-Length:") == std::string::npos, "204/304 emitted unsupported length metadata");
    }
    const auto head = server.SerializeForMethod(HttpResponse{200, "application/json", body}, "HEAD");
    require(head.is_success() && head.value().decodeUtf8().ends_with("\r\n\r\n"), "HEAD emitted content");
    require(head.value().decodeUtf8().find("Content-Length: 7\r\n") != std::string::npos, "HEAD lost GET length");
    HttpResponse response{405, "application/json", body};
    response.headers.add("Allow", "POST");
    const auto allow = server.Serialize(response);
    require(allow.is_success() && allow.value().decodeUtf8().find("Allow: POST\r\n") != std::string::npos,
            "generic application response header lost");
    response.headers.add("allow", "GET");
    require(server.Serialize(response).is_failure(), "case-insensitive duplicate response header admitted");
    response.headers.clear();
    response.headers.add("Content-Length", "999");
    require(server.Serialize(response).is_failure(), "application overrode framing length");
    require(server.Serialize(HttpResponse{200, "text/plain\r\nInjected: bad", body}).is_failure(), "header injection admitted");
}

void lifecycle() {
    auto transport = std::make_shared<MemoryTransport>();
    auto app = std::make_shared<Application>();
    Server server(transport, app, allowed());
    transport->chunks = {ByteBuffer::FromUtf8("POST /mcp HTTP/1.1\r\nHo"),
                         ByteBuffer::FromUtf8("st: local\r\nContent-Length: 2\r\n\r\n"),
                         ByteBuffer(std::vector<uint8_t>{0xff, 0xc3})};
    auto result = finish(server, server.ProcessNext({}));
    require(result.is_success() && result.value() == 200, "fragmented binary request failed: " + result.error());
    require(app->calls == 1 && app->seen.body.values() == std::vector<uint8_t>({0xff, 0xc3}), "binary body changed");
    require(transport->written.values().back() == 0xc3 && transport->closes == 1, "binary response or cleanup failed");
    transport->chunks = {ByteBuffer::FromUtf8("POST /mcp HTTP/1.1\r\nHost: local\r\nContent-Length: 0\r\n\r\npipeline")};
    result = finish(server, server.ProcessNext({}));
    require(result.is_success() && result.value() == 400 && app->calls == 1, "coalesced extra bytes admitted");
    transport->fingerprint = std::string(64, 'b');
    result = finish(server, server.ProcessNext({}));
    require(result.is_success() && result.value() == 403 && app->calls == 1, "ungranted certificate admitted");
    transport->fingerprint = std::string(64, 'a');
    transport->chunks.clear();
    result = finish(server, server.ProcessNext({}));
    require(result.is_failure() && transport->closes == 4, "incomplete request not closed");
    transport->ignoreReadLimit = true;
    transport->chunks = {ByteBuffer(std::vector<uint8_t>(32768, 'x'))};
    result = finish(server, server.ProcessNext({}));
    require(result.is_failure() && app->calls == 1 && transport->closes == 5,
            "oversized injected chunk reached accumulation/application");
}
} // namespace

int main() {
    try {
        protocol();
        responses();
        lifecycle();
        std::cout << "PipeServe grammar, raw octets, aggregate bound, response semantics and lifecycle passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PipeServe fixture failed: " << error.what() << '\n';
        return 1;
    }
}
