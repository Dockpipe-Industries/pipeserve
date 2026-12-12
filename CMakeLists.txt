cmake_minimum_required(VERSION 3.21.1)
project(PipeServe VERSION 0.1.0 LANGUAGES CXX)

find_package(PipeLangModel 0.1.0 EXACT CONFIG REQUIRED)
find_package(Threads REQUIRED)
set(PIPE_SERVE_TLS_BACKEND "" CACHE STRING "Explicit TLS backend: OpenSSL or Rustls")
set_property(CACHE PIPE_SERVE_TLS_BACKEND PROPERTY STRINGS OpenSSL Rustls)
if(PIPE_SERVE_TLS_BACKEND STREQUAL "OpenSSL")
    if(NOT PIPE_SERVE_OPENSSL_INCLUDE OR NOT PIPE_SERVE_OPENSSL_ARCH_INCLUDE
       OR NOT PIPE_SERVE_OPENSSL_SSL_LIBRARY OR NOT PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY)
        message(FATAL_ERROR "OpenSSL requires explicit include, architecture include, SSL and crypto libraries")
    endif()
    set(tls_source native/TlsTransport.cpp)
    set(tls_includes "${PIPE_SERVE_OPENSSL_INCLUDE}" "${PIPE_SERVE_OPENSSL_ARCH_INCLUDE}")
    set(tls_libraries "${PIPE_SERVE_OPENSSL_SSL_LIBRARY}" "${PIPE_SERVE_OPENSSL_CRYPTO_LIBRARY}")
elseif(PIPE_SERVE_TLS_BACKEND STREQUAL "Rustls")
    foreach(input RUSTLS_HEADER RUSTLS_LIBRARY CRYPTO_HEADER CRYPTO_LIBRARY)
        if(NOT PIPE_SERVE_${input} OR NOT PIPE_SERVE_${input}_SHA256)
            message(FATAL_ERROR "Rustls requires explicit ${input} path and SHA256")
        endif()
        file(SHA256 "${PIPE_SERVE_${input}}" actual_hash)
        if(NOT actual_hash STREQUAL PIPE_SERVE_${input}_SHA256)
            message(FATAL_ERROR "Rustls ${input} checksum mismatch")
        endif()
    endforeach()
    get_filename_component(rustls_include "${PIPE_SERVE_RUSTLS_HEADER}" DIRECTORY)
    get_filename_component(crypto_include "${PIPE_SERVE_CRYPTO_HEADER}" DIRECTORY)
    set(tls_source native/RustlsTransport.cpp)
    set(tls_includes "${rustls_include}" "${crypto_include}")
    set(tls_libraries "${PIPE_SERVE_RUSTLS_LIBRARY}" "${PIPE_SERVE_CRYPTO_LIBRARY}" ${CMAKE_DL_LIBS} m)
else()
    message(FATAL_ERROR "Select PIPE_SERVE_TLS_BACKEND=OpenSSL or Rustls explicitly; no fallback is supported")
endif()

pipelang_add_model(pipeserve-model
    PROJECT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
    SOURCE_ROOT src
    ENTRY Hosting/Server.pipe
    NAMESPACE pipeserve
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated/pipeserve-generated")

add_library(pipeserve_tls STATIC ${tls_source})
if(PIPE_SERVE_TLS_BACKEND STREQUAL "Rustls")
    target_compile_definitions(pipeserve_tls PRIVATE DEFINE_AWS_LC_RS)
endif()
add_dependencies(pipeserve_tls pipeserve-model_generate)
target_compile_features(pipeserve_tls PUBLIC cxx_std_20)
target_compile_options(pipeserve_tls PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(pipeserve_tls
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>"
        "$<INSTALL_INTERFACE:include>"
    PRIVATE ${tls_includes})
target_link_libraries(pipeserve_tls PUBLIC PipeLang::ModelRuntime Threads::Threads
    ${tls_libraries})
option(PIPE_SERVE_SANITIZE "Instrument C++ bindings and fixtures with ASan/UBSan" OFF)
if(PIPE_SERVE_SANITIZE)
    target_compile_options(pipeserve_tls PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(pipeserve_tls PUBLIC -fsanitize=address,undefined)
endif()
set_target_properties(pipeserve_tls PROPERTIES EXPORT_NAME PipeServe POSITION_INDEPENDENT_CODE ON)
add_library(PipeServe::PipeServe ALIAS pipeserve_tls)

# Export the descriptor digests from the same files installed beside the
# client sources so consumers can pin both libraries.
set(client_source_manifest "${CMAKE_CURRENT_SOURCE_DIR}/src/Client/library.json")
set(native_client_manifest "${CMAKE_CURRENT_SOURCE_DIR}/native-client/src/library.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${client_source_manifest}" "${native_client_manifest}")
file(SHA256 "${client_source_manifest}" client_source_manifest_digest)
file(SHA256 "${native_client_manifest}" native_client_manifest_digest)

install(FILES src/Client/library.json DESTINATION share/pipeserve/client)
install(DIRECTORY src/Client/ DESTINATION share/pipeserve/client/src FILES_MATCHING PATTERN "*.pipe")

install(FILES native-client/src/library.json DESTINATION share/pipeserve/client-native)
install(DIRECTORY native-client/src/ DESTINATION share/pipeserve/client-native/src FILES_MATCHING PATTERN "*.pipe")

# Stage the source-owned ports for ordinary PipeLang. The compatibility emitter
# uses the original C++-overridable interfaces and synchronous application call.
set(native_host_source "${CMAKE_CURRENT_BINARY_DIR}/native-host/src")
set(transport_port "${CMAKE_CURRENT_SOURCE_DIR}/src/Tls/ITlsTransport.pipe")
set(server_source "${CMAKE_CURRENT_SOURCE_DIR}/src/Hosting/Server.pipe")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${transport_port}" "${server_source}")

file(READ "${transport_port}" transport_source)
if(NOT transport_source MATCHES "public Interface ITlsTransport")
    message(FATAL_ERROR "Expected the compatibility ITlsTransport interface")
endif()
string(REPLACE "public Interface ITlsTransport" "public source Interface ITlsTransport"
    transport_source "${transport_source}")
file(CONFIGURE OUTPUT "${native_host_source}/Tls/ITlsTransport.pipe" CONTENT "${transport_source}" @ONLY)

file(READ "${server_source}" server)
set(legacy_dispatch "Result<HttpResponse,string> handled = application.Handle(request);")
string(FIND "${server}" "${legacy_dispatch}" dispatch_offset)
if(dispatch_offset EQUAL -1)
    message(FATAL_ERROR "Expected the compatibility application dispatch in ${server_source}")
endif()
set(native_dispatch [=[Result<HttpResponse,string> handled = await application.Handle(request, cancellation);
            if (handled.IsCancelled)
                return Result<int,string>.Cancelled("application cancelled");]=])
string(REPLACE "${legacy_dispatch}" "${native_dispatch}" server "${server}")
file(CONFIGURE OUTPUT "${native_host_source}/Hosting/Server.pipe" CONTENT "${server}" @ONLY)

set(native_host_install share/pipeserve/host)
install(FILES native-host/library.json DESTINATION "${native_host_install}")
install(DIRECTORY src/Http src/Tls DESTINATION "${native_host_install}/src"
    FILES_MATCHING PATTERN "*.pipe" PATTERN "IHttpApplication.pipe" EXCLUDE
    PATTERN "ITlsTransport.pipe" EXCLUDE)
install(DIRECTORY "${native_host_source}/" native-host/src/ DESTINATION "${native_host_install}/src"
    FILES_MATCHING PATTERN "*.pipe")

option(PIPE_SERVE_BUILD_TESTS "Build bounded parser and lifecycle fixtures" ON)
if(PIPE_SERVE_BUILD_TESTS)
    enable_testing()
    add_executable(pipeserve-tests tests/TransportTests.cpp)
    target_link_libraries(pipeserve-tests PRIVATE PipeServe::PipeServe)
    add_test(NAME PipeServeProtocol COMMAND pipeserve-tests)
    set_tests_properties(PipeServeProtocol PROPERTIES TIMEOUT 20)
    add_executable(pipeserve-tls-fixture tests/TlsFixture.cpp)
    target_link_libraries(pipeserve-tls-fixture PRIVATE PipeServe::PipeServe)
endif()

include(CMakePackageConfigHelpers)
configure_package_config_file(cmake/PipeServeConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/PipeServeConfig.cmake"
    INSTALL_DESTINATION lib/cmake/PipeServe)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/PipeServeConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY ExactVersion)
install(TARGETS pipeserve_tls EXPORT PipeServeTargets ARCHIVE DESTINATION lib)
install(FILES native/PipeServe.hpp native/TlsTransport.hpp DESTINATION include)
install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated/pipeserve-generated" DESTINATION include
    FILES_MATCHING PATTERN "*.hpp")
install(EXPORT PipeServeTargets NAMESPACE PipeServe:: DESTINATION lib/cmake/PipeServe)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/PipeServeConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/PipeServeConfigVersion.cmake" DESTINATION lib/cmake/PipeServe)
install(FILES LICENSE DESTINATION share/pipeserve)
install(DIRECTORY src/ DESTINATION share/pipeserve/source
    FILES_MATCHING PATTERN "*.pipe" PATTERN Client EXCLUDE)
