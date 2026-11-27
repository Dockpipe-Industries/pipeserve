// SPDX-License-Identifier: Apache-2.0
#include "TlsTransport.hpp"
#include "TlsSupport.hpp"
#include <pipelang_crypto.h>
#include "RustlsCpp.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <string_view>

static_assert(RUSTLS_VERSION_MAJOR == 0 && RUSTLS_VERSION_MINOR == 15 && RUSTLS_VERSION_PATCH == 7,
              "PipeServe requires its qualified rustls-ffi 0.15.7 C ABI");

namespace pipeserve {
namespace {
using namespace pipelang::model;
using namespace detail;

void requireRustls(rustls_result result) {
    if (result != RUSTLS_RESULT_OK)
        throw std::runtime_error("tls.configuration: rustls rejected credentials or policy");
}

rustls_io_result socketRead(void* context, uint8_t* bytes, size_t capacity, size_t* count) noexcept {
    if (!context || !bytes || !count)
        return EINVAL;
    const auto received = ::recv(*static_cast<int*>(context), bytes, capacity, 0);
    if (received < 0)
        return errno;
    *count = static_cast<size_t>(received);
    return 0;
}

rustls_io_result socketWrite(void* context, const uint8_t* bytes, size_t length, size_t* count) noexcept {
    if (!context || !bytes || !count)
        return EINVAL;
    const auto written = ::send(*static_cast<int*>(context), bytes, length, MSG_NOSIGNAL);
    if (written < 0)
        return errno;
    *count = static_cast<size_t>(written);
    return 0;
}

uint32_t noStoredSession(void*, const rustls_slice_bytes*, int, uint8_t*, size_t, size_t*) noexcept {
    return RUSTLS_RESULT_NOT_FOUND;
}

uint32_t discardSession(void*, const rustls_slice_bytes*, const rustls_slice_bytes*) noexcept {
    return RUSTLS_RESULT_IO;
}
} // namespace

struct TlsTransport::State : detail::SocketState {
    const rustls_server_config* configuration = nullptr;
    rustls_connection* connection = nullptr;

    ~State() {
        closeConnection();
        rustls_server_config_free(configuration);
    }

    void closeConnection() noexcept {
        rustls_connection_free(connection);
        connection = nullptr;
        closeSocket();
    }

    bool flush(Clock::time_point until, CancellationToken cancellation) {
        while (rustls_connection_wants_write(connection)) {
            if (Clock::now() >= until || cancellation.is_cancelled())
                return false;
            size_t count = 0;
            const auto result = rustls_connection_write_tls(connection, socketWrite, &descriptor, &count);
            if (result == 0 && count > 0)
                continue;
            if ((result == EAGAIN || result == EWOULDBLOCK || result == EINTR)
                && waitFor(descriptor, POLLOUT, until, cancellation))
                continue;
            return false;
        }
        return true;
    }

    bool receive(Clock::time_point until, CancellationToken cancellation) {
        while (Clock::now() < until && !cancellation.is_cancelled()) {
            size_t count = 0;
            const auto result = rustls_connection_read_tls(connection, socketRead, &descriptor, &count);
            if (result == 0)
                return count > 0 && rustls_connection_process_new_packets(connection) == RUSTLS_RESULT_OK;
            if ((result == EAGAIN || result == EWOULDBLOCK || result == EINTR)
                && waitFor(descriptor, POLLIN, until, cancellation))
                continue;
            return false;
        }
        return false;
    }
};

TlsTransport::TlsTransport(const TlsConfiguration& configuration) : state_(std::make_unique<State>()) {
    const auto version = rustls_version();
    if (!version.data || std::string_view(version.data, version.len) != "rustls-ffi/0.15.7/rustls/0.23.46/aws-lc-rs"
        || pipelang_crypto_abi_version() != 1)
        throw std::runtime_error("tls.abi_version: unqualified rustls or crypto library");

    using Provider = std::unique_ptr<const rustls_crypto_provider, decltype(&rustls_crypto_provider_free)>;
    Provider provider(rustls_aws_lc_rs_crypto_provider(), rustls_crypto_provider_free);
    if (!provider)
        throw std::runtime_error("tls.configuration: AWS-LC provider unavailable");

    using RootsBuilder = std::unique_ptr<rustls_root_cert_store_builder, decltype(&rustls_root_cert_store_builder_free)>;
    RootsBuilder rootsBuilder(rustls_root_cert_store_builder_new(), rustls_root_cert_store_builder_free);
    if (!rootsBuilder)
        throw std::runtime_error("tls.configuration: root builder unavailable");
    requireRustls(rustls_root_cert_store_builder_load_roots_from_file(
        rootsBuilder.get(), configuration.clientAuthorityFile.c_str(), true));
    const rustls_root_cert_store* rootsRaw = nullptr;
    requireRustls(rustls_root_cert_store_builder_build(rootsBuilder.get(), &rootsRaw));
    using Roots = std::unique_ptr<const rustls_root_cert_store, decltype(&rustls_root_cert_store_free)>;
    Roots roots(rootsRaw, rustls_root_cert_store_free);

    using VerifierBuilder = std::unique_ptr<rustls_web_pki_client_cert_verifier_builder,
                                           decltype(&rustls_web_pki_client_cert_verifier_builder_free)>;
    VerifierBuilder verifierBuilder(
        rustls_web_pki_client_cert_verifier_builder_new_with_provider(provider.get(), roots.get()),
        rustls_web_pki_client_cert_verifier_builder_free);
    if (!verifierBuilder)
        throw std::runtime_error("tls.configuration: client verifier unavailable");
    // The maintained verifier requires a client certificate by default. Never allow anonymous peers.
    rustls_client_cert_verifier* verifierRaw = nullptr;
    requireRustls(rustls_web_pki_client_cert_verifier_builder_build(verifierBuilder.get(), &verifierRaw));
    using Verifier = std::unique_ptr<rustls_client_cert_verifier, decltype(&rustls_client_cert_verifier_free)>;
    Verifier verifier(verifierRaw, rustls_client_cert_verifier_free);

    auto certificate = readConfigurationFile(configuration.certificateFile);
    auto privateKey = readConfigurationFile(configuration.privateKeyFile);
    rustls_signing_key* signingRaw = nullptr;
    requireRustls(rustls_crypto_provider_load_key(provider.get(),
        reinterpret_cast<const uint8_t*>(privateKey.data()), privateKey.size(), &signingRaw));
    std::fill(privateKey.begin(), privateKey.end(), '\0');
    using SigningKey = std::unique_ptr<rustls_signing_key, decltype(&rustls_signing_key_free)>;
    SigningKey signing(signingRaw, rustls_signing_key_free);
    const rustls_certified_key* certifiedRaw = nullptr;
    requireRustls(rustls_certified_key_build_with_signing_key(
        reinterpret_cast<const uint8_t*>(certificate.data()), certificate.size(), signing.release(), &certifiedRaw));
    using CertifiedKey = std::unique_ptr<const rustls_certified_key, decltype(&rustls_certified_key_free)>;
    CertifiedKey certified(certifiedRaw, rustls_certified_key_free);
    requireRustls(rustls_certified_key_keys_match(certified.get()));

    const uint16_t versions[] = {RUSTLS_TLS_VERSION_TLSV1_3, RUSTLS_TLS_VERSION_TLSV1_2};
    rustls_server_config_builder* builderRaw = nullptr;
    requireRustls(rustls_server_config_builder_new_custom(provider.get(), versions, 2, &builderRaw));
    using Builder = std::unique_ptr<rustls_server_config_builder, decltype(&rustls_server_config_builder_free)>;
    Builder builder(builderRaw, rustls_server_config_builder_free);
    rustls_server_config_builder_set_client_verifier(builder.get(), verifier.get());
    const rustls_certified_key* keys[] = {certified.get()};
    requireRustls(rustls_server_config_builder_set_certified_keys(builder.get(), keys, 1));
    requireRustls(rustls_server_config_builder_set_send_tls13_tickets(builder.get(), 0));
    rustls_server_config_builder_set_persistence(builder.get(), noStoredSession, discardSession);
    requireRustls(rustls_server_config_builder_build(builder.release(), &state_->configuration));
    state_->listen(configuration);
}

TlsTransport::~TlsTransport() = default;

const char* TlsTransport::backend() noexcept {
    return "Rustls";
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
        return Result<AcceptedConnection>::Failure("tls.busy: a connection is already active");
    const auto acceptDeadline = Clock::now() + std::chrono::seconds(30);
    if (!waitFor(state_->listener, POLLIN, acceptDeadline, cancellation)) {
        if (cancellation.is_cancelled())
            return Result<AcceptedConnection>::Cancelled("tls.cancelled: accept cancelled");
        return Result<AcceptedConnection>::Failure("tls.timeout: accept deadline exceeded");
    }
    state_->descriptor = ::accept4(state_->listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (state_->descriptor < 0)
        return Result<AcceptedConnection>::Failure("tls.socket: accept failed");
    if (rustls_server_connection_new(state_->configuration, &state_->connection) != RUSTLS_RESULT_OK) {
        state_->closeConnection();
        return Result<AcceptedConnection>::Failure("tls.connection: initialization failed");
    }
    rustls_connection_set_buffer_limit(state_->connection, 65536);
    const auto handshakeDeadline = Clock::now() + std::chrono::seconds(5);
    bool verified = true;
    while (rustls_connection_is_handshaking(state_->connection)) {
        if (!state_->flush(handshakeDeadline, cancellation)
            || !state_->receive(handshakeDeadline, cancellation)) {
            verified = false;
            break;
        }
    }
    if (verified)
        verified = state_->flush(handshakeDeadline, cancellation);
    const rustls_certificate* peer = verified ? rustls_connection_get_peer_certificate(state_->connection, 0) : nullptr;
    const uint8_t* der = nullptr;
    size_t derLength = 0;
    std::array<unsigned char, 32> digest{};
    if (peer) {
        verified = rustls_certificate_get_der(peer, &der, &derLength) == RUSTLS_RESULT_OK
            && der && derLength > 0 && derLength <= 1024 * 1024
            && pipelang_crypto_v1_sha256(der, derLength, digest.data(), digest.size()) == 0;
    } else {
        verified = false;
    }
    if (!verified) {
        state_->closeConnection();
        if (cancellation.is_cancelled())
            return Result<AcceptedConnection>::Cancelled("tls.cancelled: handshake cancelled");
        return Result<AcceptedConnection>::Failure("tls.authentication: client certificate rejected");
    }
    state_->identity = nextConnectionIdentity();
    state_->deadline = Clock::now() + std::chrono::seconds(15);
    return Result<AcceptedConnection>::Success({state_->identity, hexFingerprint(digest.data(), digest.size())});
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
        size_t count = 0;
        const auto result = rustls_connection_read(state_->connection, buffer.data(),
                                                   static_cast<size_t>(maxReadBytes), &count);
        if (result == RUSTLS_RESULT_OK && count > 0)
            return Result<ByteBuffer>::Success(ByteBuffer(std::vector<uint8_t>(buffer.begin(), buffer.begin() + count)));
        if (result != RUSTLS_RESULT_OK && result != RUSTLS_RESULT_PLAINTEXT_EMPTY)
            return Result<ByteBuffer>::Failure("tls.read: encrypted stream rejected");
        if (!state_->flush(state_->deadline, cancellation) || !state_->receive(state_->deadline, cancellation))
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
    if (!state_->connection || connection != state_->identity || payload.size() > 131072)
        return Result<std::int64_t>::Failure("tls.invalid_handle: unknown connection or invalid write");
    BlockSocketSignal signalGuard;
    size_t cursor = 0;
    while (cursor < payload.size() && Clock::now() < state_->deadline && !cancellation.is_cancelled()) {
        size_t count = 0;
        const auto result = rustls_connection_write(state_->connection,
            reinterpret_cast<const uint8_t*>(payload.data()) + cursor, payload.size() - cursor, &count);
        if (result != RUSTLS_RESULT_OK || count == 0)
            return Result<std::int64_t>::Failure("tls.write: plaintext refused");
        cursor += count;
        if (!state_->flush(state_->deadline, cancellation)) {
            if (cancellation.is_cancelled())
                return Result<std::int64_t>::Cancelled("tls.cancelled: write cancelled");
            return Result<std::int64_t>::Failure("tls.write: stream closed or deadline exceeded");
        }
    }
    if (cursor == payload.size())
        return Result<std::int64_t>::Success(static_cast<std::int64_t>(cursor));
    if (cancellation.is_cancelled())
        return Result<std::int64_t>::Cancelled("tls.cancelled: write cancelled");
    return Result<std::int64_t>::Failure("tls.timeout: response deadline exceeded");
}

Result<void> TlsTransport::Close(std::int64_t connection) {
    std::unique_lock operation(state_->mutex, std::try_to_lock);
    if (!operation.owns_lock())
        return Result<void>::Failure("tls.busy: operation already active");
    if (!state_->connection || connection != state_->identity)
        return Result<void>::Failure("tls.invalid_handle: unknown or closed connection");
    BlockSocketSignal signalGuard;
    rustls_connection_send_close_notify(state_->connection);
    // Best-effort bounded TLS shutdown. Resource release is authoritative even if the peer has left.
    state_->flush(Clock::now() + std::chrono::milliseconds(100), CancellationToken{});
    state_->closeConnection();
    return Result<void>::Success();
}

} // namespace pipeserve
