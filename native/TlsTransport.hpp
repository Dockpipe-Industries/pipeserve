// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "PipeServe.hpp"
#include <memory>
#include <string>

namespace pipeserve {

struct TlsConfiguration {
    std::string address = "127.0.0.1";
    unsigned short port = 8765;
    std::string certificateFile;
    std::string privateKeyFile;
    std::string clientAuthorityFile;
};

// Only verified TLS identities and bounded raw octets cross this boundary.
// Request parsing, policy, routing and response framing belong to PipeLang.
class TlsTransport final : public ITlsTransport {
public:
    static constexpr unsigned int NativeContractVersion = 2;
    static const char* backend() noexcept;

    explicit TlsTransport(const TlsConfiguration& configuration);
    ~TlsTransport() override;
    TlsTransport(const TlsTransport&) = delete;
    TlsTransport& operator=(const TlsTransport&) = delete;

    pipelang::model::Result<AcceptedConnection> Accept(pipelang::model::CancellationToken cancellation) override;
    pipelang::model::Result<pipelang::model::ByteBuffer> Read(std::int64_t connection, std::int64_t maxReadBytes,
                                                   pipelang::model::CancellationToken cancellation) override;
    pipelang::model::Result<std::int64_t> Write(std::int64_t connection, pipelang::model::ByteBuffer bytes,
                                              pipelang::model::CancellationToken cancellation) override;
    pipelang::model::Result<void> Close(std::int64_t connection) override;
    unsigned short port() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace pipeserve
