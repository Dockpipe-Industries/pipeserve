// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "TlsTransport.hpp"
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fstream>
#include <limits>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace pipeserve::detail {
using Clock = std::chrono::steady_clock;
using pipelang::model::CancellationToken;

class BlockSocketSignal {
public:
    BlockSocketSignal() {
        sigemptyset(&blocked_);
        sigaddset(&blocked_, SIGPIPE);
        sigset_t pending;
        sigpending(&pending);
        wasPending_ = sigismember(&pending, SIGPIPE) == 1;
        if (pthread_sigmask(SIG_BLOCK, &blocked_, &previous_) != 0)
            throw std::runtime_error("tls.signal_mask: unavailable");
    }

    ~BlockSocketSignal() {
        if (!wasPending_) {
            const timespec immediate{0, 0};
            while (sigtimedwait(&blocked_, nullptr, &immediate) < 0 && errno == EINTR) {}
        }
        pthread_sigmask(SIG_SETMASK, &previous_, nullptr);
    }

private:
    sigset_t blocked_;
    sigset_t previous_;
    bool wasPending_ = false;
};

inline bool waitFor(int descriptor, short events, Clock::time_point deadline, CancellationToken cancellation) {
    while (!cancellation.is_cancelled() && Clock::now() < deadline) {
        pollfd pending{descriptor, events, 0};
        const int ready = ::poll(&pending, 1, 50);
        if (ready < 0 && errno != EINTR)
            return false;
        if (ready > 0)
            return (pending.revents & events) != 0;
    }
    return false;
}

inline std::int64_t nextConnectionIdentity() {
    static std::atomic<std::int64_t> next{1};
    auto expected = next.load(std::memory_order_relaxed);
    while (expected < std::numeric_limits<std::int64_t>::max()) {
        if (next.compare_exchange_weak(expected, expected + 1, std::memory_order_relaxed))
            return expected;
    }
    throw std::runtime_error("tls.handle_limit: exhausted");
}

class SocketState {
public:
    int listener = -1;
    unsigned short boundPort = 0;
    int descriptor = -1;
    std::int64_t identity = 0;
    Clock::time_point deadline;
    std::mutex mutex;

    ~SocketState() {
        closeSocket();
        if (listener >= 0)
            ::close(listener);
    }

    void listen(const TlsConfiguration& configuration) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(configuration.port);
        if (inet_pton(AF_INET, configuration.address.c_str(), &address.sin_addr) != 1)
            throw std::runtime_error("tls.configuration: an explicit IPv4 listen address is required");
        listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (listener < 0)
            throw std::runtime_error("tls.socket: unavailable");
        int reuse = 1;
        ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0
            || ::listen(listener, 4) != 0)
            throw std::runtime_error("tls.listen: failed");
        socklen_t length = sizeof(address);
        if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) != 0)
            throw std::runtime_error("tls.listen: address unavailable");
        boundPort = ntohs(address.sin_port);
    }

    void closeSocket() noexcept {
        if (descriptor >= 0) {
            ::shutdown(descriptor, SHUT_RDWR);
            ::close(descriptor);
            descriptor = -1;
        }
        identity = 0;
    }
};

inline std::string hexFingerprint(const unsigned char* digest, std::size_t length) {
    constexpr char hex[] = "0123456789abcdef";
    std::string fingerprint;
    fingerprint.reserve(length * 2);
    for (std::size_t index = 0; index < length; ++index) {
        fingerprint += hex[digest[index] >> 4];
        fingerprint += hex[digest[index] & 15];
    }
    return fingerprint;
}

inline std::string readConfigurationFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("tls.configuration: file unavailable");
    std::string contents(1024 * 1024 + 1, '\0');
    input.read(contents.data(), static_cast<std::streamsize>(contents.size()));
    const auto length = input.gcount();
    if (length <= 0 || length > 1024 * 1024)
        throw std::runtime_error("tls.configuration: file must contain 1 byte to 1 MiB");
    contents.resize(static_cast<std::size_t>(length));
    return contents;
}

} // namespace pipeserve::detail
