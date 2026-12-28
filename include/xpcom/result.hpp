#pragma once

#include <cstdint>
#include <type_traits>

#include "xpcom/abi.hpp"

namespace xpcom {

// ABI-stable status code compatible with COM HRESULT / XPCOM nsresult conventions:
// - Bit 31 == 0 (>= 0): Success
// - Bit 31 == 1 (< 0):  Failure
enum class Result : int32_t {
  // Success codes
  Ok = 0,
  False = 1,

  // Standard COM / XPCOM failure codes (0x8000xxxx / 0x8007xxxx)
  ErrFailure = static_cast<int32_t>(0x80004005u),
  ErrNotImplemented = static_cast<int32_t>(0x80004001u),
  ErrNoInterface = static_cast<int32_t>(0x80004002u),
  ErrInvalidPointer = static_cast<int32_t>(0x80004003u),
  ErrAborted = static_cast<int32_t>(0x80004004u),
  ErrUnexpected = static_cast<int32_t>(0x8000FFFFu),
  ErrOutOfMemory = static_cast<int32_t>(0x8007000Eu),
  ErrInvalidArg = static_cast<int32_t>(0x80070057u),

  // Extended XPCOM-style domain codes (0x8004xxxx)
  ErrNotInitialized = static_cast<int32_t>(0x80040100u),
  ErrAlreadyInitialized = static_cast<int32_t>(0x80040101u),
  ErrNotFound = static_cast<int32_t>(0x80040102u),
  ErrAlreadyExists = static_cast<int32_t>(0x80040103u),
  ErrFactoryNotRegistered = static_cast<int32_t>(0x80040154u),
  ErrModuleLoadFailed = static_cast<int32_t>(0x80040155u),
  ErrAbiMismatch = static_cast<int32_t>(0x80040156u),
  ErrExpired = static_cast<int32_t>(0x80040157u),
  ErrShutdown = static_cast<int32_t>(0x80040158u),
  ErrWouldBlock = static_cast<int32_t>(0x80040159u),
  ErrOutOfRange = static_cast<int32_t>(0x8004015Au),
};

static_assert(sizeof(Result) == sizeof(int32_t), "Result must be 32-bit");
static_assert(std::is_trivially_copyable_v<Result>, "Result must be trivially copyable");

constexpr bool Succeeded(Result r) noexcept {
  return static_cast<int32_t>(r) >= 0;
}

constexpr bool Failed(Result r) noexcept {
  return static_cast<int32_t>(r) < 0;
}

// Human-readable name for a Result code (null-terminated static string).
XPCOM_API const char* ResultToString(Result r) noexcept;

}  // namespace xpcom

// Concise early-return macros for Result propagation without exceptions.
#define XPCOM_TRY(expr)                         \
  do {                                          \
    const ::xpcom::Result xpcom_res_ = (expr);  \
    if (::xpcom::Failed(xpcom_res_)) {          \
      return xpcom_res_;                        \
    }                                           \
  } while (0)

#define XPCOM_ENSURE_ARG_POINTER(ptr)           \
  do {                                          \
    if ((ptr) == nullptr) {                     \
      return ::xpcom::Result::ErrInvalidPointer;\
    }                                           \
  } while (0)

#define XPCOM_ENSURE_TRUE(cond, err)            \
  do {                                          \
    if (!(cond)) {                              \
      return (err);                             \
    }                                           \
  } while (0)
