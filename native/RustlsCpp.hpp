// SPDX-License-Identifier: Apache-2.0
#pragma once

// rustls-ffi 0.15.7's C header repeats the rustls_result tag as a uint32_t
// typedef in its pre-C23 branch, which C++ rejects. Its existing fixed-width
// enum branch is valid C++20 and preserves the official uint32 C ABI. Select
// that branch only while including the exact, checksum-admitted upstream header.
#include <cstdarg>
#include <cstdbool>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#pragma push_macro("__STDC_VERSION__")
#undef __STDC_VERSION__
#define __STDC_VERSION__ 202311L
extern "C" {
#include <rustls.h>
}
#pragma pop_macro("__STDC_VERSION__")

static_assert(RUSTLS_VERSION_MAJOR == 0 && RUSTLS_VERSION_MINOR == 15 && RUSTLS_VERSION_PATCH == 7,
              "PipeServe requires its qualified rustls-ffi 0.15.7 C ABI");
static_assert(sizeof(rustls_result) == sizeof(uint32_t));
