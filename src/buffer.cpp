#include <cstring>
#include <new>
#include <vector>

#include "xpcom/implements.hpp"
#include "xpcom/slice.hpp"

namespace xpcom {

namespace {

class HeapBuffer final : public Implements<HeapBuffer, IBuffer> {
 public:
  HeapBuffer(const uint8_t* data, size_t size, bool nul_terminate) : size_(size) {
    storage_.resize(size + (nul_terminate ? 1u : 0u));
    if (size > 0 && data != nullptr) {
      std::memcpy(storage_.data(), data, size);
    }
    if (nul_terminate) {
      storage_[size] = 0;
    }
  }

  XPCOM_METHOD_IMPL(const uint8_t*) Data() const override {
    return storage_.empty() ? nullptr : storage_.data();
  }

  XPCOM_METHOD_IMPL(size_t) Size() const override { return size_; }

 private:
  std::vector<uint8_t> storage_;
  size_t size_;
};

}  // namespace

Result CreateBuffer(ByteSlice bytes, IBuffer** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  if (bytes.length > 0 && bytes.data == nullptr) {
    return Result::ErrInvalidArg;
  }
  try {
    ComPtr<IBuffer> buf = MakeComAs<IBuffer, HeapBuffer>(bytes.data, bytes.length, false);
    *out = buf.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

Result CreateStringBuffer(StringView text, IBuffer** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  if (text.length > 0 && text.data == nullptr) {
    return Result::ErrInvalidArg;
  }
  try {
    ComPtr<IBuffer> buf = MakeComAs<IBuffer, HeapBuffer>(
        reinterpret_cast<const uint8_t*>(text.data), text.length, true);
    *out = buf.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

}  // namespace xpcom
