// SPDX-License-Identifier: Apache-2.0
// Test-only application: production consumers inject their own PipeLang model.
#include "TlsTransport.hpp"
#include <atomic>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

using namespace pipelang::model;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::size_t descriptorCount() {
    std::size_t result = 0;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
        (void)entry;
        ++result;
    }
    return result;
}

void cancelledRead(const pipeserve::TlsConfiguration& configuration) {
    pipeserve::TlsTransport transport(configuration);
    std::cout << transport.port() << std::endl;
    const auto accepted = transport.Accept({});
    require(accepted.is_success(), "read cancellation fixture handshake failed");
    const auto identity = accepted.value().id;
    require(accepted.value().peerFingerprint.size() == 64, "verified peer identity missing");
    require(transport.Read(identity, 0, {}).is_failure(), "zero read limit admitted");
    require(transport.Read(identity, 4097, {}).is_failure(), "oversized read limit admitted");
    CancellationSource cancellation;
    Result<ByteBuffer> read;
    std::thread waiting([&] { read = transport.Read(identity, 1, cancellation.token()); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    cancellation.cancel();
    waiting.join();
    require(read.is_cancelled(), "in-flight encrypted read cancellation lost");
    require(transport.Write(identity, ByteBuffer::FromUtf8("x"), cancellation.token()).is_cancelled(),
            "cancelled write performed I/O");
    require(transport.Close(identity).is_success(), "cancelled read cleanup failed");
    require(transport.Close(identity).is_failure(), "closed handle remained valid");
}

void cancelledHandshake(const pipeserve::TlsConfiguration& configuration) {
    pipeserve::TlsTransport transport(configuration);
    const int client = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    require(client >= 0, "raw peer socket unavailable");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(transport.port());
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int connected = ::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    if (connected != 0) {
        ::close(client);
        throw std::runtime_error("raw peer could not connect");
    }
    CancellationSource cancellation;
    Result<pipeserve::AcceptedConnection> accepted;
    std::thread waiting([&] { accepted = transport.Accept(cancellation.token()); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    cancellation.cancel();
    waiting.join();
    ::close(client);
    require(accepted.is_cancelled(), "in-flight TLS handshake cancellation lost");
}


void boundary(const pipeserve::TlsConfiguration& configuration) {
    require(pipeserve::TlsTransport::NativeContractVersion == 2, "native contract version changed");
    const auto before = descriptorCount();
    cancelledHandshake(configuration);
    require(descriptorCount() == before, "cancelled handshake leaked descriptors");
    for (int round = 0; round < 8; ++round) {
        pipeserve::TlsTransport transport(configuration);
        require(transport.port() != 0, "listener did not initialize");
        require(transport.Read(-1, 4096, {}).is_failure(), "invalid read handle accepted");
        require(transport.Write(-1, ByteBuffer::FromUtf8("bytes"), {}).is_failure(), "invalid write handle accepted");
        require(transport.Close(-1).is_failure(), "invalid close handle accepted");
        CancellationSource cancelled;
        cancelled.cancel();
        require(transport.Accept(cancelled.token()).is_cancelled(), "cancelled accept started");
    }
    require(descriptorCount() == before, "reinitialization leaked socket descriptors");
    {
        auto invalid = configuration;
        invalid.certificateFile += ".missing";
        bool failed = false;
        try {
            pipeserve::TlsTransport refused(invalid);
        } catch (const std::exception&) {
            failed = true;
        }
        require(failed, "missing server certificate accepted");
    }
    require(descriptorCount() == before, "failed construction leaked descriptors");
    {
        auto mismatched = configuration;
        mismatched.privateKeyFile = (std::filesystem::path(configuration.privateKeyFile).parent_path() / "client.key").string();
        bool failed = false;
        try {
            pipeserve::TlsTransport refused(mismatched);
        } catch (const std::exception&) {
            failed = true;
        }
        require(failed, "mismatched certificate and private key accepted");
    }
    require(descriptorCount() == before, "mismatched key construction leaked descriptors");
    {
        pipeserve::TlsTransport transport(configuration);
        CancellationSource cancellation;
        std::atomic<bool> started{false};
        Result<pipeserve::AcceptedConnection> first;
        std::thread waiting([&] {
            started.store(true, std::memory_order_release);
            first = transport.Accept(cancellation.token());
        });
        while (!started.load(std::memory_order_acquire))
            std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CancellationSource alreadyCancelled;
        alreadyCancelled.cancel();
        const auto overlapping = transport.Accept(alreadyCancelled.token());
        cancellation.cancel();
        waiting.join();
        require(overlapping.is_failure() && overlapping.error().find("tls.busy") == 0,
                "concurrent native accept was not refused");
        require(first.is_cancelled(), "in-flight accept cancellation was lost");
    }
    require(descriptorCount() == before, "cancelled accept leaked descriptors");
    std::cout << "Native contract2 " << pipeserve::TlsTransport::backend()
              << ": invalid handles, cancellation, concurrent attempt, repeated cleanup passed\n";
}

class FixtureApplication final : public pipeserve::IHttpApplication {
public:
    Result<pipeserve::HttpResponse> Handle(pipeserve::HttpRequest request) override {
        pipeserve::HttpResponse response{200, "application/octet-stream", request.body};
        if (request.path == "/fixture/204")
            response.status = 204;
        else if (request.path == "/fixture/304")
            response.status = 304;
        else if (request.path == "/fixture/205")
            response.status = 205;
        else if (request.path == "/fixture/allow") {
            response.status = 405;
            response.headers.add("Allow", "POST");
        }
        return Result<pipeserve::HttpResponse>::Success(response);
    }
};
} // namespace

int main(int argc, char** argv) {
    if (argc != 5)
        return 2;
    try {
        pipeserve::TlsConfiguration configuration;
        configuration.port = 0;
        if (std::string(argv[1]) == "--boundary" || std::string(argv[1]) == "--cancel-read") {
            configuration.certificateFile = argv[2];
            configuration.privateKeyFile = argv[3];
            configuration.clientAuthorityFile = argv[4];
            if (std::string(argv[1]) == "--cancel-read")
                cancelledRead(configuration);
            else
                boundary(configuration);
            return 0;
        }
        configuration.certificateFile = argv[1];
        configuration.privateKeyFile = argv[2];
        configuration.clientAuthorityFile = argv[3];
        auto transport = std::make_shared<pipeserve::TlsTransport>(configuration);
        auto app = std::make_shared<FixtureApplication>();
        auto grants = List<std::string>::Empty();
        grants.add(argv[4]);
        pipeserve::Server server(transport, app, grants);
        std::cout << transport->port() << std::endl;
        for (int attempt = 0; attempt < 30; ++attempt) {
            auto task = server.ProcessNext(CancellationToken{});
            while (!task.completed()) {
                server.poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            // Every accepted opaque handle has been closed by the authored finally.
            require(transport->Read(attempt + 1, 4096, {}).is_failure(), "stale handle remained readable");
            require(transport->Close(attempt + 1).is_failure(), "closed handle accepted twice");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "TLS fixture failed: " << error.what() << '\n';
        return 1;
    }
}
