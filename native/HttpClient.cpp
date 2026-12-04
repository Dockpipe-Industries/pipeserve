// SPDX-License-Identifier: Apache-2.0
#include "HttpClient.hpp"

#include "BlockSocketSignal.hpp"

#include <curl/curl.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <arpa/inet.h>
#include <charconv>
#include <chrono>
#include <exception>
#include <memory>
#include <string_view>

namespace pipeserve {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using pipelang::model::ByteBuffer;
using pipelang::model::CancellationToken;
using SendResult = pipelang::model::Result<ClientResponse>;

constexpr std::size_t MaxHeaderBytes = 32 * 1024;
constexpr std::size_t MaxHeaders = 128;
constexpr std::size_t MaxPemBytes = 256 * 1024;
constexpr auto CancellationInterval = 20ms;
constexpr auto HybridGroup = "X25519MLKEM768";

bool isToken(std::string_view value) {
    constexpr std::string_view characters =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!#$%&'*+-.^_`|~";
    return !value.empty() && value.find_first_not_of(characters) == value.npos;
}

std::string lowercase(std::string_view value) {
    std::string result(value);
    for (char& character : result) {
        if (character >= 'A' && character <= 'Z')
            character += 'a' - 'A';
    }
    return result;
}

bool validOrigin(std::string_view origin, bool tls) {
    const auto prefix = tls ? std::string_view{"https://"} : "http://";
    if (!origin.starts_with(prefix))
        return false;
    const auto authority = origin.substr(prefix.size());
    const auto delimiter = authority.find(':');
    if (delimiter == authority.npos || delimiter > 15)
        return false;
    const std::string host(authority.substr(0, delimiter));
    in_addr address{};
    if (!host.starts_with("127.") || inet_pton(AF_INET, host.c_str(), &address) != 1 ||
        host.find('\0') != host.npos)
        return false;
    const auto portText = authority.substr(delimiter + 1);
    if (portText.empty() || portText.size() > 5 || portText.front() == '0')
        return false;
    unsigned port = 0;
    const auto parsed = std::from_chars(portText.data(), portText.data() + portText.size(), port);
    return parsed.ec == std::errc{} && parsed.ptr == portText.data() + portText.size() && port <= 65535;
}

bool validTarget(std::string_view target) {
    if (target.empty() || target.size() > 8192 || target.front() != '/')
        return false;
    return std::ranges::all_of(target, [](unsigned char character) {
        return character >= '!' && character <= '~' && character != '#' && character != '\\';
    });
}

bool validHeaderValue(const ByteBuffer& value, bool asciiOnly) {
    return std::ranges::all_of(value.values(), [asciiOnly](unsigned char character) {
        return character == '\t' || (character >= ' ' && character != 127 && (!asciiOnly || character < 128));
    });
}

const char* validateRequest(const ClientRequest& request, bool tls) {
    if (!validOrigin(request.origin, tls) || !validTarget(request.target) ||
        request.method.size() > 32 || !isToken(request.method) || request.method == "CONNECT" ||
        (request.method == "HEAD" && request.body.length() != 0) ||
        request.timeoutMilliseconds < 1 || request.timeoutMilliseconds > 60000 ||
        request.maxRequestBytes < 0 || request.maxResponseBytes < 0 ||
        request.maxRequestBytes > static_cast<std::int64_t>(pipelang::model::maximumByteBufferBytes) ||
        request.maxResponseBytes > static_cast<std::int64_t>(pipelang::model::maximumByteBufferBytes))
        return "http.invalid_request";
    if (request.body.length() > request.maxRequestBytes)
        return "http.request_body_limit";

    const auto& identity = request.tls;
    const bool hasAuthority = identity.authorityPem.length() != 0;
    const bool hasCertificate = identity.certificatePem.length() != 0;
    const bool hasKey = identity.privateKeyPem.length() != 0;
    if (hasAuthority != tls || hasCertificate != hasKey || (!tls && (hasCertificate || identity.requireHybridKeyExchange)) ||
        identity.authorityPem.values().size() > MaxPemBytes ||
        identity.certificatePem.values().size() > MaxPemBytes ||
        identity.privateKeyPem.values().size() > MaxPemBytes)
        return "http.invalid_tls_configuration";

    if (request.headers.count() > static_cast<std::int64_t>(MaxHeaders))
        return "http.request_header_limit";
    std::size_t headerBytes = 0;
    for (const auto& header : request.headers.values()) {
        headerBytes += header.name.size() + header.value.values().size() + 4;
        if (headerBytes > MaxHeaderBytes)
            return "http.request_header_limit";
        if (!isToken(header.name) || !validHeaderValue(header.value, true))
            return "http.invalid_header";
        const auto name = lowercase(header.name);
        if (name == "host" || name == "content-length" || name == "transfer-encoding" ||
            name == "connection" || name == "upgrade" || name == "expect" || name == "te" ||
            name == "trailer" || name.starts_with("proxy-"))
            return "http.invalid_header";
    }
    return nullptr;
}

class CurlRuntime {
public:
    CurlRuntime() : initialized_(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {}
    ~CurlRuntime() {
        if (initialized_)
            curl_global_cleanup();
    }

    bool supportsClient() const {
        if (!initialized_)
            return false;
        const auto* version = curl_version_info(CURLVERSION_NOW);
        return version && (version->features & CURL_VERSION_THREADSAFE) &&
            version->ssl_version && std::string_view(version->ssl_version).starts_with("OpenSSL/");
    }

private:
    bool initialized_;
};

class RequestHeaders {
public:
    ~RequestHeaders() { curl_slist_free_all(headers_); }

    bool add(const std::string& line) {
        auto* updated = curl_slist_append(headers_, line.c_str());
        if (!updated)
            return false;
        headers_ = updated;
        return true;
    }

    curl_slist* get() const { return headers_; }

private:
    curl_slist* headers_ = nullptr;
};

struct Transfer {
    CancellationToken cancellation;
    Clock::time_point deadline;
    std::size_t bodyLimit;
    ClientResponse response;
    std::vector<std::uint8_t> body;
    std::size_t headerBytes = 0;
    std::size_t headerCount = 0;
    const char* failure = nullptr;
    bool insideHeaders = false;
    bool tlsAlert = false;
    bool requireHybridKeyExchange = false;
};

int progress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
    const auto& transfer = *static_cast<Transfer*>(data);
    return transfer.cancellation.is_cancelled() || Clock::now() >= transfer.deadline;
}

std::size_t writeBody(char* bytes, std::size_t size, std::size_t count, void* data) noexcept {
    auto& transfer = *static_cast<Transfer*>(data);
    const auto length = size * count;
    if (length > transfer.bodyLimit - transfer.body.size()) {
        transfer.failure = "http.response_body_limit";
        return 0;
    }
    try {
        transfer.body.insert(transfer.body.end(), bytes, bytes + length);
        return length;
    } catch (const std::exception&) {
        transfer.failure = "http.resource_failure";
        return 0;
    }
}

std::string_view trimFieldValue(std::string_view value) {
    constexpr std::string_view whitespace = " \t\r\n";
    const auto start = value.find_first_not_of(whitespace);
    if (start == value.npos)
        return {};
    return value.substr(start, value.find_last_not_of(whitespace) - start + 1);
}

std::size_t writeHeader(char* bytes, std::size_t size, std::size_t count, void* data) noexcept {
    auto& transfer = *static_cast<Transfer*>(data);
    const std::string_view line(bytes, size * count);
    if (line.size() > MaxHeaderBytes - transfer.headerBytes) {
        transfer.failure = "http.response_header_limit";
        return 0;
    }
    transfer.headerBytes += line.size();
    try {
        if (line.starts_with("HTTP/")) {
            transfer.response.headers = {};
            transfer.insideHeaders = true;
        } else if (line == "\r\n" || line == "\n") {
            transfer.insideHeaders = false;
        } else if (transfer.insideHeaders) {
            if (++transfer.headerCount > MaxHeaders) {
                transfer.failure = "http.response_header_limit";
                return 0;
            }
            const auto delimiter = line.find(':');
            const auto name = line.substr(0, delimiter);
            if (delimiter == line.npos || !isToken(name)) {
                transfer.failure = "http.invalid_response_header";
                return 0;
            }
            const auto value = trimFieldValue(line.substr(delimiter + 1));
            auto body = ByteBuffer(std::vector<std::uint8_t>(value.begin(), value.end()));
            if (!validHeaderValue(body, false)) {
                transfer.failure = "http.invalid_response_header";
                return 0;
            }
            ClientHeader header{};
            header.name = lowercase(name);
            header.value = std::move(body);
            transfer.response.headers.add(std::move(header));
        }
        return line.size();
    } catch (const std::exception&) {
        transfer.failure = "http.resource_failure";
        return 0;
    }
}

int tlsTransferIndex() {
    static const int index = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return index;
}

void observeTlsAlert(const SSL* ssl, int event, int value) noexcept {
    if ((event & SSL_CB_READ_ALERT) != SSL_CB_READ_ALERT || (value >> 8) != SSL3_AL_FATAL)
        return;
    auto* transfer = static_cast<Transfer*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), tlsTransferIndex()));
    if (transfer)
        transfer->tlsAlert = true;
}

bool configureHybridGroup(SSL_CTX* context) noexcept {
    const bool marked = ERR_set_mark() == 1;
    const bool supported = SSL_CTX_set1_groups_list(context, HybridGroup) == 1;
    if (marked)
        ERR_pop_to_mark();
    else
        ERR_clear_error();
    return supported;
}

bool supportsHybridGroup() {
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
    return context && configureHybridGroup(context.get());
}

CURLcode configureTls(CURL*, void* context, void* data) noexcept {
    auto* ssl = static_cast<SSL_CTX*>(context);
    auto* transfer = static_cast<Transfer*>(data);
    if (transfer->requireHybridKeyExchange && !configureHybridGroup(ssl)) {
        transfer->failure = "http.hybrid_key_exchange_unavailable";
        return CURLE_SSL_CONNECT_ERROR;
    }
    const auto index = tlsTransferIndex();
    if (index < 0 || SSL_CTX_set_ex_data(ssl, index, data) != 1)
        return CURLE_OUT_OF_MEMORY;
    SSL_CTX_set_info_callback(ssl, observeTlsAlert);
    SSL_CTX_set_keylog_callback(ssl, nullptr);
    return CURLE_OK;
}

curl_blob borrowPem(const ByteBuffer& bytes) {
    return {const_cast<std::uint8_t*>(bytes.values().data()), bytes.values().size(), CURL_BLOB_NOCOPY};
}

bool configureIdentity(CURL* easy, const ClientTlsIdentity& identity, Transfer& transfer) {
    auto authority = borrowPem(identity.authorityPem);
    const long tlsVersion = identity.requireHybridKeyExchange
        ? CURL_SSLVERSION_TLSv1_3 | CURL_SSLVERSION_MAX_TLSv1_3
        : CURL_SSLVERSION_TLSv1_2;
    if (curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_SSLVERSION, tlsVersion) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_CAINFO, static_cast<const char*>(nullptr)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_CAPATH, static_cast<const char*>(nullptr)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_CAINFO_BLOB, &authority) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_SSL_CTX_FUNCTION, static_cast<curl_ssl_ctx_callback>(configureTls)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_SSL_CTX_DATA, &transfer) != CURLE_OK)
        return false;

    if (identity.certificatePem.length() == 0)
        return true;

    auto certificate = borrowPem(identity.certificatePem);
    auto key = borrowPem(identity.privateKeyPem);
    return curl_easy_setopt(easy, CURLOPT_SSLCERTTYPE, "PEM") == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_SSLKEYTYPE, "PEM") == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_SSLCERT_BLOB, &certificate) == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_SSLKEY_BLOB, &key) == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_KEYPASSWD, "") == CURLE_OK;
}

bool configureHttp(CURL* easy, const ClientRequest& request, Transfer& transfer, RequestHeaders& headers) {
    bool hasContentType = false;
    for (const auto& header : request.headers.values()) {
        const auto& bytes = header.value.values();
        const auto value = std::string(bytes.begin(), bytes.end());
        const auto line = value.empty() ? header.name + ";" : header.name + ": " + value;
        if (!headers.add(line))
            return false;
        hasContentType |= lowercase(header.name) == "content-type";
    }
    if (!headers.add("Expect:") || (!hasContentType && !headers.add("Content-Type:")))
        return false;

    using namespace std::chrono;
    const auto remaining = ceil<milliseconds>(transfer.deadline - Clock::now()).count();
    const auto url = request.origin + request.target;
    if (curl_easy_setopt(easy, CURLOPT_URL, url.c_str()) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https") != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_PATH_AS_IS, 1L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_PROXY, "") != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, 1L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, static_cast<long>(std::max<std::int64_t>(1, remaining))) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, static_cast<curl_write_callback>(writeHeader)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_HEADERDATA, &transfer) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, static_cast<curl_write_callback>(writeBody)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, &transfer) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, static_cast<curl_xferinfo_callback>(progress)) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &transfer) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers.get()) != CURLE_OK)
        return false;

    if (request.method == "HEAD" && curl_easy_setopt(easy, CURLOPT_NOBODY, 1L) != CURLE_OK)
        return false;
    if (request.body.length() != 0 || request.method == "POST" || request.method == "PUT" ||
        request.method == "PATCH") {
        const auto* data = request.body.length() == 0 ?
            "" : reinterpret_cast<const char*>(request.body.values().data());
        if (curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.length())) != CURLE_OK ||
            curl_easy_setopt(easy, CURLOPT_POSTFIELDS, data) != CURLE_OK)
            return false;
    }
    return curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, request.method.c_str()) == CURLE_OK;
}

class ActiveTransfer {
public:
    ActiveTransfer(CURLM* multi, CURL* easy) : multi_(multi), easy_(easy) {}
    ~ActiveTransfer() { curl_multi_remove_handle(multi_, easy_); }

private:
    CURLM* multi_;
    CURL* easy_;
};

SendResult finish(CURLcode status, CURL* easy, Transfer& transfer) {
    if (transfer.cancellation.is_cancelled())
        return SendResult::Cancelled("http.cancelled");
    if (Clock::now() >= transfer.deadline || status == CURLE_OPERATION_TIMEDOUT)
        return SendResult::Failure("http.timeout");
    if (transfer.failure)
        return SendResult::Failure(transfer.failure);
    if (status == CURLE_PEER_FAILED_VERIFICATION)
        return SendResult::Failure("http.tls_peer_verification");
    if (transfer.tlsAlert || status == CURLE_SSL_CONNECT_ERROR || status == CURLE_SSL_CLIENTCERT)
        return SendResult::Failure("http.tls_handshake");
    // OpenSSL-backed curl can return BAD_FUNCTION_ARGUMENT when it
    // cannot load the supplied PEM private key into the certificate context.
    if (status == CURLE_SSL_CERTPROBLEM || status == CURLE_SSL_CACERT_BADFILE ||
        status == CURLE_BAD_FUNCTION_ARGUMENT)
        return SendResult::Failure("http.invalid_tls_configuration");
    long httpStatus = 0;
    if (status != CURLE_OK || curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &httpStatus) != CURLE_OK ||
        httpStatus < 200 || httpStatus > 599)
        return SendResult::Failure("http.transport_failure");

    transfer.response.status = httpStatus;
    transfer.response.body = ByteBuffer(std::move(transfer.body));
    return SendResult::Success(std::move(transfer.response));
}

SendResult perform(CURL* easy, Transfer& transfer) {
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!multi || curl_multi_add_handle(multi.get(), easy) != CURLM_OK)
        return SendResult::Failure("http.resource_failure");
    ActiveTransfer active(multi.get(), easy);

    while (true) {
        if (transfer.cancellation.is_cancelled())
            return SendResult::Cancelled("http.cancelled");
        if (Clock::now() >= transfer.deadline)
            return SendResult::Failure("http.timeout");

        int running = 0;
        if (curl_multi_perform(multi.get(), &running) != CURLM_OK)
            return SendResult::Failure("http.transport_failure");
        if (running == 0) {
            int queued = 0;
            const auto* message = curl_multi_info_read(multi.get(), &queued);
            return message && message->msg == CURLMSG_DONE
                ? finish(message->data.result, easy, transfer)
                : SendResult::Failure("http.transport_failure");
        }

        auto remaining = std::chrono::ceil<std::chrono::milliseconds>(transfer.deadline - Clock::now());
        auto wait = std::clamp(remaining, 0ms, CancellationInterval);
        if (curl_multi_poll(multi.get(), nullptr, 0, static_cast<int>(wait.count()), nullptr) != CURLM_OK)
            return SendResult::Failure("http.transport_failure");
    }
}

} // namespace

SendResult HttpClient::Send(ClientRequest request, CancellationToken cancellation) {
    const auto started = Clock::now();
    if (cancellation.is_cancelled())
        return SendResult::Cancelled("http.cancelled");

    try {
        const bool tls = request.origin.starts_with("https://");
        if (const auto* error = validateRequest(request, tls))
            return SendResult::Failure(error);

        static const CurlRuntime runtime;
        if (!runtime.supportsClient())
            return SendResult::Failure("http.provider_unavailable");
        if (request.tls.requireHybridKeyExchange && !supportsHybridGroup())
            return SendResult::Failure("http.hybrid_key_exchange_unavailable");

        Transfer transfer{
            .cancellation = std::move(cancellation),
            .deadline = started + std::chrono::milliseconds(request.timeoutMilliseconds),
            .bodyLimit = static_cast<std::size_t>(request.maxResponseBytes),
            .response = {},
            .body = {},
            .requireHybridKeyExchange = request.tls.requireHybridKeyExchange,
        };
        detail::BlockSocketSignal signal;
        RequestHeaders headers;
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), curl_easy_cleanup);
        if (!easy || !configureHttp(easy.get(), request, transfer, headers) ||
            (tls && !configureIdentity(easy.get(), request.tls, transfer)))
            return SendResult::Failure("http.resource_failure");

        return perform(easy.get(), transfer);
    } catch (const std::exception&) {
        return SendResult::Failure("http.resource_failure");
    }
}

} // namespace pipeserve
