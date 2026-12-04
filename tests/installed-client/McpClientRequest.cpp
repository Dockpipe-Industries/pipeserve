// SPDX-License-Identifier: Apache-2.0
// Fixture protocol used by qualify_mcp.py. Credentials and request data are
// supplied on stdin or through disposable certificate paths.
#include <HttpClient.hpp>

#include <fstream>
#include <iostream>

using pipelang::model::ByteBuffer;
using pipeserve::ClientRequest;
using pipeserve::HttpClient;

namespace {

ByteBuffer readBytes(std::istream& input, std::size_t limit) {
    std::vector<std::uint8_t> bytes;
    for (char character; input.get(character);) {
        if (bytes.size() == limit)
            throw std::runtime_error("fixture input exceeded its limit");
        bytes.push_back(static_cast<std::uint8_t>(character));
    }
    return ByteBuffer(std::move(bytes));
}

ByteBuffer readPem(std::string_view path) {
    if (path.empty())
        return {};
    std::ifstream input(std::string(path), std::ios::binary);
    if (!input)
        throw std::runtime_error("fixture certificate or key unavailable");
    return readBytes(input, 256 * 1024);
}

void writeBytes(const ByteBuffer& bytes) {
    if (bytes.length() != 0)
        std::cout.write(reinterpret_cast<const char*>(bytes.values().data()), bytes.length());
}

int send(int argc, char** argv) {
    if (argc != 8)
        return 2;

    ClientRequest request{};
    request.method = argv[1];
    request.origin = argv[2];
    request.target = argv[3];
    const std::string_view bounds(argv[4]);
    if (bounds == "full") {
        request.maxRequestBytes = pipelang::model::maximumByteBufferBytes;
        request.maxResponseBytes = pipelang::model::maximumByteBufferBytes;
    } else if (bounds != "preview") {
        return 2;
    }
    request.tls.authorityPem = readPem(argv[5]);
    request.tls.certificatePem = readPem(argv[6]);
    request.tls.privateKeyPem = readPem(argv[7]);
    for (std::string line; std::getline(std::cin, line) && !line.empty();) {
        const auto delimiter = line.find(':');
        if (delimiter == line.npos)
            return 2;
        request.headers.add({line.substr(0, delimiter), ByteBuffer::FromUtf8(line.substr(delimiter + 1))});
    }
    request.body = readBytes(std::cin, request.maxRequestBytes);
    const auto result = HttpClient{}.Send(std::move(request), {});
    if (!result.is_success()) {
        std::cerr << result.error() << '\n';
        return 1;
    }

    const auto& response = result.value();
    std::cout << response.status << '\n';
    for (const auto& header : response.headers.values()) {
        std::cout << header.name << ": ";
        writeBytes(header.value);
        std::cout << "\r\n";
    }
    std::cout << "\r\n";
    writeBytes(response.body);
    return std::cout.good() ? 0 : 2;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return send(argc, argv);
    } catch (const std::exception&) {
        std::cerr << "invalid fixture input\n";
        return 2;
    }
}
