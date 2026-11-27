// SPDX-License-Identifier: Apache-2.0
#include "TlsTransport.hpp"
#include "TlsSupport.hpp"

#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <csignal>
#include <pthread.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace pipeserve {
namespace {
using namespace pipelang::model;
using namespace detail;

bool waitTls(SSL* tls, int result, int descriptor, Clock::time_point deadline, CancellationToken cancellation) {
    const int error = SSL_get_error(tls, result);
    if (error == SSL_ERROR_WANT_READ)
        return waitFor(descriptor, POLLIN, deadline, cancellation);
    if (error == SSL_ERROR_WANT_WRITE)
        return waitFor(descriptor, POLLOUT, deadline, cancellation);
    return false;
}

} // namespace

struct TlsTransport::State : detail::SocketState {
    SSL_CTX* context = nullptr;
    SSL* connection = nullptr;

    ~State() {
        closeConnection();
        if (context)
            SSL_CTX_free(context);
    }

    void closeConnection() {
        // Closing the socket is bounded; do not wait for a peer close_notify.
        if (connection) {
            SSL_free(connection);
            connection = nullptr;
        }
        closeSocket();
    }
};

TlsTransport::TlsTransport(const TlsConfiguration& configuration) : state_(std::make_unique<State>()) {
    state_->context = SSL_CTX_new(TLS_server_method());
    if (!state_->context)
        throw std::runtime_error("TLS context unavailable");
    if (!SSL_CTX_set_min_proto_version(state_->context, TLS1_2_VERSION))
        throw std::runtime_error("TLS version configuration failed");
    SSL_CTX_set_verify(state_->context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    SSL_CTX_set_verify_depth(state_->context, 4);
    SSL_CTX_set_session_cache_mode(state_->context, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(state_->context, 0);
    SSL_CTX_set_options(state_->context, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_TICKET);
    if (SSL_CTX_use_certificate_chain_file(state_->context, configuration.certificateFile.c_str()) != 1
        || SSL_CTX_use_PrivateKey_file(state_->context, configuration.privateKeyFile.c_str(), SSL_FILETYPE_PEM) != 1
        || SSL_CTX_check_private_key(state_->context) != 1
        || SSL_CTX_load_verify_locations(state_->context, configuration.clientAuthorityFile.c_str(), nullptr) != 1)
        throw std::runtime_error("TLS certificate, private key or client authority unavailable");
    state_->listen(configuration);
}

TlsTransport::~TlsTransport() = default;

const char* TlsTransport::backend() noexcept {
    return "OpenSSL";
}

unsigned short TlsTransport::port() const {
    return state_->boundPort;
}

Result<AcceptedConnection> TlsTransport::Accept(CancellationToken cancellation) {
    std::unique_lock operation(state_->mutex, std::try_to_lock);
    if (!operation.owns_lock())
        return Result<AcceptedConnection>::Failure("tls.busy: operation already active");
    BlockSocketSignal signalGuard;
    if (state_->connection)
        return Result<AcceptedConnection>::Failure("a TLS connection is already active");
    const auto acceptDeadline = Clock::now() + std::chrono::seconds(30);
    if (!waitFor(state_->listener, POLLIN, acceptDeadline, cancellation)) {
        if (cancellation.is_cancelled())
            return Result<AcceptedConnection>::Cancelled("TLS accept cancelled");
        return Result<AcceptedConnection>::Failure("TLS accept timed out");
    }
    state_->descriptor = ::accept4(state_->listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (state_->descriptor < 0)
        return Result<AcceptedConnection>::Failure("TLS accept failed");
    state_->connection = SSL_new(state_->context);
    if (!state_->connection || SSL_set_fd(state_->connection, state_->descriptor) != 1) {
        state_->closeConnection();
        return Result<AcceptedConnection>::Failure("TLS connection unavailable");
    }
    const auto handshakeDeadline = Clock::now() + std::chrono::seconds(5);
    while (true) {
        ERR_clear_error();
        const int result = SSL_accept(state_->connection);
        if (result == 1)
            break;
        if (!waitTls(state_->connection, result, state_->descriptor, handshakeDeadline, cancellation)) {
            state_->closeConnection();
            if (cancellation.is_cancelled())
                return Result<AcceptedConnection>::Cancelled("TLS handshake cancelled");
            return Result<AcceptedConnection>::Failure("TLS client verification failed");
        }
    }
    X509* peer = SSL_get1_peer_certificate(state_->connection);
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    const bool verified = peer && SSL_get_verify_result(state_->connection) == X509_V_OK
        && X509_digest(peer, EVP_sha256(), digest.data(), &digestLength) == 1 && digestLength == 32;
    if (peer)
        X509_free(peer);
    if (!verified) {
        state_->closeConnection();
        return Result<AcceptedConnection>::Failure("TLS client verification failed");
    }
    std::string fingerprint = hexFingerprint(digest.data(), digestLength);
    state_->identity = nextConnectionIdentity();
    state_->deadline = Clock::now() + std::chrono::seconds(15);
    return Result<AcceptedConnection>::Success(AcceptedConnection{state_->identity, std::move(fingerprint)});
}

Result<ByteBuffer> TlsTransport::Read(std::int64_t connection, std::int64_t maxReadBytes,
                                    CancellationToken cancellation) {
    std::unique_lock operation(state_->mutex, std::try_to_lock);
    if (!operation.owns_lock())
        return Result<ByteBuffer>::Failure("tls.busy: operation already active");
    if (!state_->connection || connection != state_->identity)
        return Result<ByteBuffer>::Failure("tls.invalid_handle: unknown or closed connection");
    if (maxReadBytes < 1 || maxReadBytes > 4096)
        return Result<ByteBuffer>::Failure("tls.read_limit: expected 1 to 4096 bytes");
    BlockSocketSignal signalGuard;
    std::array<uint8_t, 4096> buffer{};
    while (Clock::now() < state_->deadline && !cancellation.is_cancelled()) {
        ERR_clear_error();
        const int count = SSL_read(state_->connection, buffer.data(), static_cast<int>(maxReadBytes));
        if (count > 0)
            return Result<ByteBuffer>::Success(ByteBuffer(std::vector<uint8_t>(buffer.begin(), buffer.begin() + count)));
        if (!waitTls(state_->connection, count, state_->descriptor, state_->deadline, cancellation))
            break;
    }
    if (cancellation.is_cancelled())
        return Result<ByteBuffer>::Cancelled("tls.cancelled: read cancelled");
    return Result<ByteBuffer>::Failure("tls.read: stream closed or deadline exceeded");
}

Result<std::int64_t> TlsTransport::Write(std::int64_t connection, ByteBuffer bytes, CancellationToken cancellation) {
    const auto& payload = bytes.values();
    std::unique_lock operation(state_->mutex, std::try_to_lock);
    if (!operation.owns_lock())
        return Result<std::int64_t>::Failure("tls.busy: operation already active");
    BlockSocketSignal signalGuard;
    if (!state_->connection || connection != state_->identity || payload.size() > 131072)
        return Result<std::int64_t>::Failure("invalid TLS write");
    std::size_t cursor = 0;
    while (cursor < payload.size() && Clock::now() < state_->deadline && !cancellation.is_cancelled()) {
        ERR_clear_error();
        const int count = SSL_write(state_->connection, payload.data() + cursor, static_cast<int>(payload.size() - cursor));
        if (count > 0) {
            cursor += static_cast<std::size_t>(count);
        } else if (!waitTls(state_->connection, count, state_->descriptor, state_->deadline, cancellation)) {
            if (cancellation.is_cancelled())
                return Result<std::int64_t>::Cancelled("TLS write cancelled");
            return Result<std::int64_t>::Failure("TLS write failed or timed out");
        }
    }
    if (cursor == payload.size())
        return Result<std::int64_t>::Success(static_cast<std::int64_t>(cursor));
    if (cancellation.is_cancelled())
        return Result<std::int64_t>::Cancelled("TLS write cancelled");
    return Result<std::int64_t>::Failure("TLS response deadline exceeded");
}

Result<void> TlsTransport::Close(std::int64_t connection) {
    std::unique_lock operation(state_->mutex, std::try_to_lock);
    if (!operation.owns_lock())
        return Result<void>::Failure("tls.busy: operation already active");
    if (!state_->connection || connection != state_->identity)
        return Result<void>::Failure("tls.invalid_handle: unknown or closed connection");
    BlockSocketSignal signalGuard;
    const auto shutdownDeadline = Clock::now() + std::chrono::milliseconds(100);
    while (Clock::now() < shutdownDeadline) {
        ERR_clear_error();
        const int result = SSL_shutdown(state_->connection);
        if (result == 0 || result == 1)
            break;
        if (!waitTls(state_->connection, result, state_->descriptor, shutdownDeadline, CancellationToken{}))
            break;
    }
    // Alert delivery is best effort; socket and TLS ownership are released regardless.
    state_->closeConnection();
    return Result<void>::Success();
}

} // namespace pipeserve
