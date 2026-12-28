#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "xpcom/abi.hpp"
#include "xpcom/result.hpp"
#include "xpcom/uuid.hpp"

namespace xpcom {

// Root interface of the COM/XPCOM object model.
// Every interface must inherit (non-virtually) from ISupports directly or transitively.
// Never add data members or virtual destructors to COM interfaces to preserve ABI stability.
struct ISupports {
  using BaseInterface = void;
  static constexpr IID kInterfaceId =
      Uuid::Parse("00000000-0000-0000-c000-000000000046");

  // Queries whether this object implements the interface identified by `iid`.
  // On success, writes an AddRef'd interface pointer to `*out` and returns Result::Ok.
  // On failure, sets `*out = nullptr` (if `out != nullptr`) and returns Result::ErrNoInterface.
  XPCOM_METHOD(Result) QueryInterface(const IID& iid, void** out) = 0;

  // Increments the strong reference count and returns the new count (advisory).
  XPCOM_METHOD(uint32_t) AddRef() = 0;

  // Decrements the strong reference count, destroying the object when it reaches 0.
  // Returns the remaining count (advisory).
  XPCOM_METHOD(uint32_t) Release() = 0;

 protected:
  ~ISupports() = default;
};

}  // namespace xpcom

// Declares a COM interface with its base interface and compile-time UUID metadata.
// Usage:
//   struct IGreeter : public ::xpcom::ISupports {
//     XPCOM_DECLARE_INTERFACE(IGreeter, ::xpcom::ISupports, "a1b2c3d4-...")
//     XPCOM_METHOD(xpcom::Result) Greet(...) = 0;
//   };
#define XPCOM_DECLARE_INTERFACE(InterfaceName, BaseIface, UuidLiteral)         \
 public:                                                                       \
  using BaseInterface = BaseIface;                                             \
  static constexpr ::xpcom::IID kInterfaceId = ::xpcom::Uuid::Parse(UuidLiteral); \
  static_assert(!kInterfaceId.IsNull(),                                        \
                "Invalid UUID literal in XPCOM_DECLARE_INTERFACE(" #InterfaceName ")"); \
 protected:                                                                    \
  ~InterfaceName() = default;                                                  \
 public:
