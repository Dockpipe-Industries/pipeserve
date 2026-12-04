cmake_minimum_required(VERSION 3.21.1)
project(InstalledPipeServeClient LANGUAGES CXX)

find_package(PipeServe 0.1.0 EXACT CONFIG REQUIRED COMPONENTS Client)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(CTest)

add_executable(http-client-contract ../HttpClientTests.cpp)
target_link_libraries(http-client-contract PRIVATE PipeServe::Client)
add_test(NAME InstalledPipeServeClient COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../http_client_fixture.py" $<TARGET_FILE:http-client-contract>)
set_tests_properties(InstalledPipeServeClient PROPERTIES TIMEOUT 20)

add_executable(mcp-client-request McpClientRequest.cpp)
target_link_libraries(mcp-client-request PRIVATE PipeServe::Client)
