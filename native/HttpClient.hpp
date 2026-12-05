// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "pipeserve-client-generated/Model.hpp"

namespace pipeserve {

using ClientHeader = pipeserve_http_client::source::PipeServe::Client::ClientHeader;
using ClientRequest = pipeserve_http_client::source::PipeServe::Client::ClientRequest;
using ClientResponse = pipeserve_http_client::source::PipeServe::Client::ClientResponse;
using ClientTlsIdentity = pipeserve_http_client::source::PipeServe::Client::ClientTlsIdentity;
using IHttpClient = pipeserve_http_client::source::PipeServe::Client::IHttpClient;

class HttpClient final : public IHttpClient {
public:
    pipelang::model::Result<ClientResponse> Send(ClientRequest request,
                                                pipelang::model::CancellationToken cancellation) override;
};

} // namespace pipeserve
