cmake_minimum_required(VERSION 3.21.1)
project(PipeServeNativeClientPolicy LANGUAGES NONE)

find_package(PipeLangModel 0.1.0 EXACT CONFIG REQUIRED COMPONENTS NativeExecutable)
get_filename_component(sdk_bin "${PipeLangModel_GENERATOR}" DIRECTORY)
get_filename_component(PipeLangModel_SDK_PREFIX "${sdk_bin}" DIRECTORY)
set(PipeLangModel_MANIFEST "${PipeLangModel_SDK_PREFIX}/share/pipelang-model/sdk-manifest.json")
file(SHA256 "${PipeLangModel_MANIFEST}" PipeLangModel_MANIFEST_SHA256)
if(NOT IS_ABSOLUTE "${PIPESERVE_CLIENT_LIBRARY}" OR NOT PIPESERVE_CLIENT_LIBRARY_SHA256)
    message(FATAL_ERROR "Select and pin the installed PipeServe client source library")
endif()

string(REPLACE "\\" "\\\\" library_root "${PIPESERVE_CLIENT_LIBRARY}")
string(REPLACE "\"" "\\\"" library_root "${library_root}")
set(references "${CMAKE_CURRENT_BINARY_DIR}/libraries.json")
file(CONFIGURE OUTPUT "${references}" CONTENT [=[
{
  "protocol": "pipelang.source-library-references.v1",
  "libraries": [{
    "root": "@library_root@",
    "descriptor": "library.json",
    "sha256": "@PIPESERVE_CLIENT_LIBRARY_SHA256@"
  }]
}
]=] @ONLY)

pipelang_add_native_executable(policy-contract
    PROJECT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
    PROJECT_ENTRY PolicyContract.pipe
    SOURCE_LIBRARIES "${references}"
    ENTRY ClientPolicyTests.PolicyContract.Run
    TARGET linux-x64
    PROFILE release
    OUTPUT bin/policy-contract
    LLC "${PIPELANG_LLC}"
    LINKER "${PIPELANG_LINKER}"
    LINK_SDK "${PIPELANG_LINK_SDK}"
    LINK_SDK_SHA256 "${PIPELANG_LINK_SDK_SHA256}")

enable_testing()
add_test(NAME PipeServeNativeClientPolicy COMMAND "${CMAKE_CURRENT_BINARY_DIR}/bin/policy-contract")
set_tests_properties(PipeServeNativeClientPolicy PROPERTIES
    TIMEOUT 10
    PASS_REGULAR_EXPRESSION "^0[\r\n]")
