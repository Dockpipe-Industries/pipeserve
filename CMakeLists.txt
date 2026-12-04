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

option(PIPE_SERVE_BUILD_CLIENT "Build and install the outbound HTTP client" ON)
if(PIPE_SERVE_BUILD_CLIENT)
    find_package(CURL 7.85 REQUIRED)
    find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS SSL)

    pipelang_add_model(pipeserve-client-model
        PROJECT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
        SOURCE_ROOT src/Client
        ENTRY IHttpClient.pipe
        NAMESPACE pipeserve_http_client
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/client-generated/pipeserve-client-generated")

    add_library(pipeserve_client STATIC native/HttpClient.cpp)
    add_dependencies(pipeserve_client pipeserve-client-model_generate)
    target_compile_features(pipeserve_client PUBLIC cxx_std_20)
    target_compile_options(pipeserve_client PRIVATE -Wall -Wextra -Wpedantic)
    target_include_directories(pipeserve_client PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/client-generated>"
        "$<INSTALL_INTERFACE:include>")
    target_link_libraries(pipeserve_client PUBLIC PipeLang::ModelRuntime
        PRIVATE CURL::libcurl OpenSSL::SSL Threads::Threads)
    if(PIPE_SERVE_SANITIZE)
        target_compile_options(pipeserve_client PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(pipeserve_client PUBLIC -fsanitize=address,undefined)
    endif()
    set_target_properties(pipeserve_client PROPERTIES EXPORT_NAME Client POSITION_INDEPENDENT_CODE ON)
    add_library(PipeServe::Client ALIAS pipeserve_client)

    install(TARGETS pipeserve_client EXPORT PipeServeClientTargets ARCHIVE DESTINATION lib)
    install(EXPORT PipeServeClientTargets NAMESPACE PipeServe:: DESTINATION lib/cmake/PipeServe)
    install(FILES native/HttpClient.hpp DESTINATION include)
    install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/client-generated/pipeserve-client-generated"
        DESTINATION include FILES_MATCHING PATTERN "*.hpp")

    set(client_source_files ClientHeader.pipe ClientOrigin.pipe ClientOriginPolicy.pipe
        ClientRequest.pipe ClientRequestPolicy.pipe ClientResponse.pipe ClientTlsIdentity.pipe IHttpClient.pipe)
    set(client_source_manifest_entries)
    foreach(source IN LISTS client_source_files)
        set(source_file "${CMAKE_CURRENT_SOURCE_DIR}/src/Client/${source}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source_file}")
        file(SHA256 "${source_file}" source_digest)
        list(APPEND client_source_manifest_entries
            "    {\"path\": \"${source}\", \"sha256\": \"${source_digest}\"}")
        install(FILES "${source_file}" DESTINATION share/pipeserve/client/src)
    endforeach()
    list(JOIN client_source_manifest_entries ",\n" client_source_manifest_sources)
    configure_file(cmake/ClientSourceLibrary.json.in "${CMAKE_CURRENT_BINARY_DIR}/client-library.json" @ONLY)

    file(SHA256 "${CMAKE_CURRENT_BINARY_DIR}/client-library.json" client_source_manifest_digest)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/client-library.json"
        DESTINATION share/pipeserve/client RENAME library.json)
endif()

option(PIPE_SERVE_BUILD_TESTS "Build bounded parser and lifecycle fixtures" ON)
if(PIPE_SERVE_BUILD_TESTS)
    enable_testing()
    add_executable(pipeserve-tests tests/TransportTests.cpp)
    target_link_libraries(pipeserve-tests PRIVATE PipeServe::PipeServe)
    add_test(NAME PipeServeProtocol COMMAND pipeserve-tests)
    set_tests_properties(PipeServeProtocol PROPERTIES TIMEOUT 20)
    if(PIPE_SERVE_BUILD_CLIENT)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_executable(pipeserve-client-tests tests/HttpClientTests.cpp)
        target_link_libraries(pipeserve-client-tests PRIVATE PipeServe::Client)
        add_test(NAME PipeServeHttpClient COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/http_client_fixture.py" $<TARGET_FILE:pipeserve-client-tests>)
        set_tests_properties(PipeServeHttpClient PROPERTIES TIMEOUT 20)
    endif()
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
