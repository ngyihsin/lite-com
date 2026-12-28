#pragma once

#include <cstddef>
#include <type_traits>
#include <utility>

#include "xpcom/result.hpp"
#include "xpcom/supports.hpp"
#include "xpcom/uuid.hpp"

namespace xpcom {

// Intrusive reference-counted smart pointer for COM/XPCOM interfaces.
// Semantics:
// - Constructing from a raw T* AddRefs it (refcount starts at 0 on new objects).
// - ComPtr<T>::Adopt(raw) takes ownership of an already-AddRef'd pointer.
// - Put() / PutVoid() safely bind to COM out-parameters without leaks or UB.
template <typename T>
class ComPtr {
 public:
  class VoidOutParam {
   public:
    explicit VoidOutParam(ComPtr& owner) noexcept : owner_(owner) {
      owner_.Reset();
    }
    ~VoidOutParam() noexcept {
      if (raw_ != nullptr) {
        owner_.ptr_ = static_cast<T*>(raw_);
      }
    }
    VoidOutParam(const VoidOutParam&) = delete;
    VoidOutParam& operator=(const VoidOutParam&) = delete;

    operator void**() noexcept { return &raw_; }

   private:
    ComPtr& owner_;
    void* raw_ = nullptr;
  };

  constexpr ComPtr() noexcept = default;
  constexpr ComPtr(std::nullptr_t) noexcept {}

  // Acquires a new reference to `ptr` (AddRef).
  ComPtr(T* ptr) noexcept : ptr_(ptr) {
    if (ptr_ != nullptr) {
      ptr_->AddRef();
    }
  }

  ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
    if (ptr_ != nullptr) {
      ptr_->AddRef();
    }
  }

  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  ComPtr(const ComPtr<U>& other) noexcept : ptr_(other.Get()) {
    if (ptr_ != nullptr) {
      ptr_->AddRef();
    }
  }

  ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) {
    other.ptr_ = nullptr;
  }

  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  ComPtr(ComPtr<U>&& other) noexcept : ptr_(other.Detach()) {}

  ~ComPtr() noexcept {
    if (ptr_ != nullptr) {
      ptr_->Release();
    }
  }

  // Adopts an already-AddRef'd raw pointer without calling AddRef().
  static ComPtr Adopt(T* ptr) noexcept {
    ComPtr p;
    p.ptr_ = ptr;
    return p;
  }

  ComPtr& operator=(std::nullptr_t) noexcept {
    Reset();
    return *this;
  }

  ComPtr& operator=(T* ptr) noexcept {
    Reset(ptr);
    return *this;
  }

  ComPtr& operator=(const ComPtr& other) noexcept {
    Reset(other.ptr_);
    return *this;
  }

  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  ComPtr& operator=(const ComPtr<U>& other) noexcept {
    Reset(other.Get());
    return *this;
  }

  ComPtr& operator=(ComPtr&& other) noexcept {
    if (this != &other) {
      T* old = ptr_;
      ptr_ = other.ptr_;
      other.ptr_ = nullptr;
      if (old != nullptr) {
        old->Release();
      }
    }
    return *this;
  }

  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  ComPtr& operator=(ComPtr<U>&& other) noexcept {
    T* old = ptr_;
    ptr_ = other.Detach();
    if (old != nullptr) {
      old->Release();
    }
    return *this;
  }

  T* Get() const noexcept { return ptr_; }
  T* operator->() const noexcept { return ptr_; }
  T& operator*() const noexcept { return *ptr_; }
  explicit operator bool() const noexcept { return ptr_ != nullptr; }

  // Releases ownership without calling Release() and returns the raw pointer.
  T* Detach() noexcept {
    T* raw = ptr_;
    ptr_ = nullptr;
    return raw;
  }

  // Releases any currently held pointer and optionally AddRefs `ptr`.
  void Reset(T* ptr = nullptr) noexcept {
    if (ptr != nullptr) {
      ptr->AddRef();
    }
    T* old = ptr_;
    ptr_ = ptr;
    if (old != nullptr) {
      old->Release();
    }
  }

  // Releases current pointer and returns address of internal pointer for typed out-params.
  T** Put() noexcept {
    Reset();
    return &ptr_;
  }

  // Releases current pointer and returns a strict-aliasing-safe void** proxy for QueryInterface.
  VoidOutParam PutVoid() noexcept {
    return VoidOutParam(*this);
  }

  // Queries for interface U, writing into `out`.
  template <typename U>
  Result As(ComPtr<U>& out) const noexcept {
    out.Reset();
    if (ptr_ == nullptr) {
      return Result::ErrInvalidPointer;
    }
    return ptr_->QueryInterface(InterfaceId<U>(), out.PutVoid());
  }

  // Queries for interface U, returning an empty ComPtr on failure.
  template <typename U>
  ComPtr<U> As() const noexcept {
    ComPtr<U> out;
    if (ptr_ != nullptr) {
      (void)ptr_->QueryInterface(InterfaceId<U>(), out.PutVoid());
    }
    return out;
  }

  void Swap(ComPtr& other) noexcept {
    std::swap(ptr_, other.ptr_);
  }

 private:
  template <typename U>
  friend class ComPtr;

  T* ptr_ = nullptr;
};

template <typename T, typename U>
bool operator==(const ComPtr<T>& a, const ComPtr<U>& b) noexcept {
  return a.Get() == b.Get();
}

template <typename T, typename U>
bool operator!=(const ComPtr<T>& a, const ComPtr<U>& b) noexcept {
  return a.Get() != b.Get();
}

template <typename T>
bool operator==(const ComPtr<T>& a, std::nullptr_t) noexcept {
  return a.Get() == nullptr;
}

template <typename T>
bool operator==(std::nullptr_t, const ComPtr<T>& a) noexcept {
  return a.Get() == nullptr;
}

template <typename T>
bool operator!=(const ComPtr<T>& a, std::nullptr_t) noexcept {
  return a.Get() != nullptr;
}

template <typename T>
bool operator!=(std::nullptr_t, const ComPtr<T>& a) noexcept {
  return a.Get() != nullptr;
}

// Convenience free functions mirroring XPCOM's do_QueryInterface.
template <typename To, typename From>
ComPtr<To> QueryInterface(From* ptr, Result* out_result = nullptr) noexcept {
  ComPtr<To> result;
  if (ptr == nullptr) {
    if (out_result != nullptr) {
      *out_result = Result::ErrInvalidPointer;
    }
    return result;
  }
  const Result hr = ptr->QueryInterface(InterfaceId<To>(), result.PutVoid());
  if (out_result != nullptr) {
    *out_result = hr;
  }
  return result;
}

template <typename To, typename From>
ComPtr<To> QueryInterface(const ComPtr<From>& ptr, Result* out_result = nullptr) noexcept {
  return QueryInterface<To>(ptr.Get(), out_result);
}

// COM Identity check: returns true iff `a` and `b` refer to the same underlying object.
template <typename A, typename B>
bool SameObject(A* a, B* b) noexcept {
  if (a == nullptr || b == nullptr) {
    return a == nullptr && b == nullptr;
  }
  ComPtr<ISupports> sa = QueryInterface<ISupports>(a);
  ComPtr<ISupports> sb = QueryInterface<ISupports>(b);
  return sa.Get() != nullptr && sa.Get() == sb.Get();
}

template <typename A, typename B>
bool SameObject(const ComPtr<A>& a, const ComPtr<B>& b) noexcept {
  return SameObject(a.Get(), b.Get());
}

}  // namespace xpcom
