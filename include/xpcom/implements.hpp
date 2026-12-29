#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "xpcom/com_ptr.hpp"
#include "xpcom/result.hpp"
#include "xpcom/supports.hpp"
#include "xpcom/uuid.hpp"
#include "xpcom/weak_ref.hpp"

namespace xpcom {

namespace detail {

template <typename Target, typename... List>
struct ContainsType : std::disjunction<std::is_same<Target, List>...> {};

template <typename First, typename... Rest>
struct FirstType {
  using type = First;
};

// Walks an interface's BaseInterface chain to match `iid` without virtual inheritance ambiguity.
template <typename Derived, typename BranchIface, typename CurIface>
bool MatchInterfaceChain(Derived* self, const IID& iid, void** out) noexcept {
  if constexpr (std::is_same_v<CurIface, void> || std::is_same_v<CurIface, ISupports>) {
    return false;
  } else {
    if (iid == InterfaceId<CurIface>()) {
      *out = static_cast<CurIface*>(static_cast<BranchIface*>(self));
      return true;
    }
    return MatchInterfaceChain<Derived, BranchIface, typename CurIface::BaseInterface>(
        self, iid, out);
  }
}

template <typename Derived, typename... Ifaces>
bool MatchAnyInterface(Derived* self, const IID& iid, void** out) noexcept {
  return (MatchInterfaceChain<Derived, Ifaces, Ifaces>(self, iid, out) || ...);
}

// Lock-free thread-safe control block shared between an ImplementsWeak object and its WeakPtrs.
class WeakControlBlock final : public IWeakReference {
 public:
  explicit WeakControlBlock(ISupports* target) noexcept
      : target_(target), strong_count_(0), weak_count_(1) {}

  XPCOM_METHOD_IMPL(Result) QueryInterface(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    if (iid == InterfaceId<IWeakReference>() || iid == InterfaceId<ISupports>()) {
      *out = static_cast<IWeakReference*>(this);
      AddRef();
      return Result::Ok;
    }
    *out = nullptr;
    return Result::ErrNoInterface;
  }

  XPCOM_METHOD_IMPL(uint32_t) AddRef() override {
    return weak_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  XPCOM_METHOD_IMPL(uint32_t) Release() override {
    const uint32_t prev = weak_count_.fetch_sub(1, std::memory_order_acq_rel);
    if (prev == 1) {
      delete this;
      return 0;
    }
    return prev - 1;
  }

  XPCOM_METHOD_IMPL(Result) Resolve(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;

    uint32_t count = strong_count_.load(std::memory_order_acquire);
    while (IsAlive(count)) {
      if (strong_count_.compare_exchange_weak(
              count, count + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
        const Result hr = target_->QueryInterface(iid, out);
        target_->Release();
        return hr;
      }
    }
    return Result::ErrExpired;
  }

  XPCOM_METHOD_IMPL(bool) IsExpired() const override {
    return !IsAlive(strong_count_.load(std::memory_order_acquire));
  }

  uint32_t AddStrongRef() noexcept {
    return strong_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  uint32_t ReleaseStrongRef() noexcept {
    return strong_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
  }

  // Called once the strong count has dropped to 0, right before the target is deleted.
  // Balanced AddRef/Release pairs made by the target's destructor then count from a biased
  // value, so they cannot reach 0 again and weak references keep reporting "expired".
  void BeginDestroy() noexcept {
    strong_count_.store(kDestroyingBit, std::memory_order_release);
  }

 private:
  static constexpr uint32_t kDestroyingBit = 0x80000000u;

  static constexpr bool IsAlive(uint32_t count) noexcept {
    return count != 0 && (count & kDestroyingBit) == 0;
  }

  ~WeakControlBlock() = default;

  ISupports* target_;
  std::atomic<uint32_t> strong_count_;
  std::atomic<uint32_t> weak_count_;
};

}  // namespace detail

// Zero-boilerplate CRTP base implementing thread-safe atomic refcounting and
// automatic QueryInterface (including full BaseInterface inheritance chains and
// canonical ISupports identity across multiple interfaces).
//
// Example:
//   class GreeterImpl : public xpcom::Implements<GreeterImpl, IGreeter, ICalculator> {
//     ...
//   };
template <typename Derived, typename... Ifaces>
class Implements : public Ifaces... {
  static_assert(sizeof...(Ifaces) > 0, "Implements requires at least one COM interface");

 public:
  using PrimaryInterface = typename detail::FirstType<Ifaces...>::type;

  // Returns the single canonical ISupports* for COM identity guarantees.
  ISupports* AsCanonicalSupports() noexcept {
    return static_cast<ISupports*>(static_cast<PrimaryInterface*>(this));
  }

  XPCOM_METHOD_IMPL(Result) QueryInterface(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;

    if (iid == InterfaceId<ISupports>()) {
      *out = AsCanonicalSupports();
      AddRef();
      return Result::Ok;
    }

    if (detail::MatchAnyInterface<Derived, Ifaces...>(
            static_cast<Derived*>(this), iid, out)) {
      AddRef();
      return Result::Ok;
    }

    return Result::ErrNoInterface;
  }

  XPCOM_METHOD_IMPL(uint32_t) AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  XPCOM_METHOD_IMPL(uint32_t) Release() override {
    const uint32_t prev = ref_count_.fetch_sub(1, std::memory_order_acq_rel);
    if (prev == 1) {
      // Stabilize the count so a balanced AddRef/Release in the destructor (e.g. a temporary
      // ComPtr to `this`) cannot drop it to 0 again and delete the object twice.
      ref_count_.store(1, std::memory_order_relaxed);
      delete static_cast<Derived*>(this);
      return 0;
    }
    return prev - 1;
  }

 protected:
  Implements() noexcept = default;
  virtual ~Implements() = default;

 private:
  std::atomic<uint32_t> ref_count_{0};
};

// Same as Implements<Derived, Ifaces...>, plus lock-free thread-safe weak reference support.
// Automatically implements ISupportsWeakReference.
template <typename Derived, typename... Ifaces>
class ImplementsWeak : public Ifaces..., public ISupportsWeakReference {
  static_assert(sizeof...(Ifaces) > 0, "ImplementsWeak requires at least one COM interface");
  static_assert(!detail::ContainsType<ISupportsWeakReference, Ifaces...>::value,
                "ImplementsWeak already inherits ISupportsWeakReference; do not list it again");

 public:
  using PrimaryInterface = typename detail::FirstType<Ifaces...>::type;

  ISupports* AsCanonicalSupports() noexcept {
    return static_cast<ISupports*>(static_cast<PrimaryInterface*>(this));
  }

  XPCOM_METHOD_IMPL(Result) QueryInterface(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;

    if (iid == InterfaceId<ISupports>()) {
      *out = AsCanonicalSupports();
      AddRef();
      return Result::Ok;
    }

    if (iid == InterfaceId<ISupportsWeakReference>()) {
      *out = static_cast<ISupportsWeakReference*>(this);
      AddRef();
      return Result::Ok;
    }

    if (detail::MatchAnyInterface<Derived, Ifaces...>(
            static_cast<Derived*>(this), iid, out)) {
      AddRef();
      return Result::Ok;
    }

    return Result::ErrNoInterface;
  }

  XPCOM_METHOD_IMPL(uint32_t) AddRef() override {
    return control_block_->AddStrongRef();
  }

  XPCOM_METHOD_IMPL(uint32_t) Release() override {
    const uint32_t remaining = control_block_->ReleaseStrongRef();
    if (remaining == 0) {
      // The control block must stay usable while the destructor runs; ~ImplementsWeak drops it.
      control_block_->BeginDestroy();
      delete static_cast<Derived*>(this);
      return 0;
    }
    return remaining;
  }

  XPCOM_METHOD_IMPL(Result) GetWeakReference(IWeakReference** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    control_block_->AddRef();
    *out = control_block_;
    return Result::Ok;
  }

 protected:
  ImplementsWeak() : control_block_(new detail::WeakControlBlock(AsCanonicalSupports())) {}

  virtual ~ImplementsWeak() {
    // Also covers destruction without Release(), e.g. when a derived constructor throws.
    control_block_->BeginDestroy();
    control_block_->Release();
  }

 private:
  detail::WeakControlBlock* control_block_;
};

// Allocates a COM implementation class and wraps it in a ComPtr<Impl>.
template <typename Impl, typename... Args>
ComPtr<Impl> MakeCom(Args&&... args) {
  return ComPtr<Impl>(new Impl(std::forward<Args>(args)...));
}

// Allocates a COM implementation class and immediately returns it as ComPtr<Interface>.
template <typename Interface, typename Impl, typename... Args>
ComPtr<Interface> MakeComAs(Args&&... args) {
  ComPtr<Impl> obj = MakeCom<Impl>(std::forward<Args>(args)...);
  return ComPtr<Interface>(static_cast<Interface*>(obj.Get()));
}

}  // namespace xpcom
