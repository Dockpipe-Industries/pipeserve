// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "pipeserve-generated/Model.hpp"

namespace pipeserve {
using AcceptedConnection = source::PipeServe::Tls::AcceptedConnection;
using ITlsTransport = source::PipeServe::Tls::ITlsTransport;
using HttpRequest = source::PipeServe::Http::HttpRequest;
using HttpResponse = source::PipeServe::Http::HttpResponse;
using ParsedHead = source::PipeServe::Http::ParsedHead;
using IHttpApplication = source::PipeServe::Http::IHttpApplication;
using Server = source::PipeServe::Hosting::Server;
} // namespace pipeserve
