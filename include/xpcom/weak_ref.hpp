#pragma once

#include <type_traits>

#include "xpcom/com_ptr.hpp"
#include "xpcom/result.hpp"
#include "xpcom/supports.hpp"

namespace xpcom {

// Cross-ABI weak reference handle.
// Call Resolve() to atomically promote to a strong interface reference if the target is still alive.
struct IWeakReference : public ISupports {
  XPCOM_DECLARE_INTERFACE(IWeakReference, ISupports, "9188bc85-f92e-11d2-81ef-0060083a0bcf")

  // Atomically promotes the weak reference to a strong reference of type `iid`.
  // Returns Result::Ok on success, Result::ErrExpired if the target has been destroyed,
  // or Result::ErrNoInterface if alive but does not implement `iid`.
  XPCOM_METHOD(Result) Resolve(const IID& iid, void** out) = 0;

  // Advisory check whether the target has already expired.
  XPCOM_METHOD(bool) IsExpired() const = 0;
};

// Implemented by COM objects that support weak referencing (e.g. via ImplementsWeak<...>).
struct ISupportsWeakReference : public ISupports {
  XPCOM_DECLARE_INTERFACE(ISupportsWeakReference, ISupports,
                          "9188bc86-f92e-11d2-81ef-0060083a0bcf")

  // Returns an AddRef'd IWeakReference pointing to this object.
  XPCOM_METHOD(Result) GetWeakReference(IWeakReference** out) = 0;
};

// Typed C++ smart weak pointer over IWeakReference.
// Similar to std::weak_ptr<T>, but works across COM interface & DLL boundaries.
template <typename T>
class WeakPtr {
 public:
  constexpr WeakPtr() noexcept = default;
  constexpr WeakPtr(std::nullptr_t) noexcept {}

  explicit WeakPtr(ComPtr<IWeakReference> weak_ref) noexcept
      : weak_ref_(std::move(weak_ref)) {}

  // Constructs a WeakPtr from any object implementing ISupportsWeakReference.
  // If the object is null or does not support weak references, this WeakPtr is empty.
  template <typename U>
  static WeakPtr From(U* obj) noexcept {
    if (obj == nullptr) {
      return WeakPtr{};
    }
    ComPtr<ISupportsWeakReference> swr = QueryInterface<ISupportsWeakReference>(obj);
    if (!swr) {
      return WeakPtr{};
    }
    ComPtr<IWeakReference> wr;
    if (Failed(swr->GetWeakReference(wr.Put()))) {
      return WeakPtr{};
    }
    return WeakPtr(std::move(wr));
  }

  template <typename U>
  static WeakPtr From(const ComPtr<U>& obj) noexcept {
    return From(obj.Get());
  }

  // Atomically locks the weak pointer and returns a strong ComPtr<T> (or null if expired).
  ComPtr<T> Lock(Result* out_result = nullptr) const noexcept {
    ComPtr<T> strong;
    if (!weak_ref_) {
      if (out_result != nullptr) {
        *out_result = Result::ErrExpired;
      }
      return strong;
    }
    const Result hr = weak_ref_->Resolve(InterfaceId<T>(), strong.PutVoid());
    if (out_result != nullptr) {
      *out_result = hr;
    }
    return strong;
  }

  bool Expired() const noexcept {
    return !weak_ref_ || weak_ref_->IsExpired();
  }

  void Reset() noexcept {
    weak_ref_.Reset();
  }

  explicit operator bool() const noexcept {
    return static_cast<bool>(weak_ref_);
  }

  IWeakReference* RawWeakReference() const noexcept {
    return weak_ref_.Get();
  }

 private:
  ComPtr<IWeakReference> weak_ref_;
};

// Convenience helper: auto weak = xpcom::MakeWeak<IGreeter>(obj);
template <typename T, typename U>
WeakPtr<T> MakeWeak(U* obj) noexcept {
  return WeakPtr<T>::From(obj);
}

template <typename T, typename U>
WeakPtr<T> MakeWeak(const ComPtr<U>& obj) noexcept {
  return WeakPtr<T>::From(obj.Get());
}

}  // namespace xpcom
