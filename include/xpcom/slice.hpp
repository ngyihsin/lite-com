#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

#include "xpcom/abi.hpp"
#include "xpcom/com_ptr.hpp"
#include "xpcom/result.hpp"
#include "xpcom/supports.hpp"

namespace xpcom {

// ABI-stable borrowed UTF-8 / byte string view (safe to pass across DLL/compiler boundaries).
struct StringView {
  const char* data = nullptr;
  size_t length = 0;

  constexpr StringView() noexcept = default;
  constexpr StringView(const char* ptr, size_t len) noexcept : data(ptr), length(len) {}

  constexpr StringView(const char* cstr) noexcept
      : data(cstr), length(cstr != nullptr ? std::char_traits<char>::length(cstr) : 0) {}

  constexpr StringView(std::string_view sv) noexcept
      : data(sv.data()), length(sv.size()) {}

  StringView(const std::string& s) noexcept
      : data(s.data()), length(s.size()) {}

  constexpr bool Empty() const noexcept { return length == 0; }

  constexpr std::string_view ToStd() const noexcept {
    return data != nullptr ? std::string_view(data, length) : std::string_view{};
  }

  std::string ToString() const {
    return data != nullptr ? std::string(data, length) : std::string{};
  }
};

// ABI-stable borrowed read-only byte slice.
struct ByteSlice {
  const uint8_t* data = nullptr;
  size_t length = 0;

  constexpr ByteSlice() noexcept = default;
  constexpr ByteSlice(const uint8_t* ptr, size_t len) noexcept : data(ptr), length(len) {}
  constexpr bool Empty() const noexcept { return length == 0; }
};

// ABI-stable borrowed mutable byte slice.
struct MutableByteSlice {
  uint8_t* data = nullptr;
  size_t length = 0;

  constexpr MutableByteSlice() noexcept = default;
  constexpr MutableByteSlice(uint8_t* ptr, size_t len) noexcept : data(ptr), length(len) {}
  constexpr bool Empty() const noexcept { return length == 0; }
};

static_assert(std::is_standard_layout_v<StringView>, "StringView must be standard-layout");
static_assert(std::is_trivially_copyable_v<StringView>, "StringView must be trivially copyable");
static_assert(std::is_standard_layout_v<ByteSlice>, "ByteSlice must be standard-layout");
static_assert(std::is_trivially_copyable_v<ByteSlice>, "ByteSlice must be trivially copyable");
static_assert(std::is_standard_layout_v<MutableByteSlice>, "MutableByteSlice must be standard-layout");
static_assert(std::is_trivially_copyable_v<MutableByteSlice>, "MutableByteSlice must be trivially copyable");

// ABI-safe reference-counted immutable byte/string buffer.
// Allows returning dynamically allocated strings or binary payloads across DLL boundaries
// without requiring caller and callee to share the same heap allocator.
struct IBuffer : public ISupports {
  XPCOM_DECLARE_INTERFACE(IBuffer, ISupports, "4a9e3b20-6f12-4c8d-9a41-7e83c2b104f1")

  XPCOM_METHOD(const uint8_t*) Data() const = 0;
  XPCOM_METHOD(size_t) Size() const = 0;

  // Inline C++ convenience helpers (non-virtual, do not affect vtable ABI).
  StringView AsStringView() const noexcept {
    return StringView(reinterpret_cast<const char*>(Data()), Size());
  }

  std::string_view AsStdStringView() const noexcept {
    return AsStringView().ToStd();
  }

  std::string ToString() const {
    return AsStringView().ToString();
  }

  ByteSlice AsByteSlice() const noexcept {
    return ByteSlice(Data(), Size());
  }
};

// Creates an IBuffer copying `bytes`. Returned pointer is AddRef'd.
XPCOM_API Result CreateBuffer(ByteSlice bytes, IBuffer** out) noexcept;

// Creates an IBuffer copying a UTF-8 string (also NUL-terminated internally for C interop).
XPCOM_API Result CreateStringBuffer(StringView text, IBuffer** out) noexcept;

// C++ convenience wrappers returning ComPtr<IBuffer>.
inline ComPtr<IBuffer> MakeBuffer(ByteSlice bytes) noexcept {
  ComPtr<IBuffer> buf;
  (void)CreateBuffer(bytes, buf.Put());
  return buf;
}

inline ComPtr<IBuffer> MakeStringBuffer(StringView text) noexcept {
  ComPtr<IBuffer> buf;
  (void)CreateStringBuffer(text, buf.Put());
  return buf;
}

}  // namespace xpcom
