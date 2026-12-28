#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>

#include "xpcom/abi.hpp"
#include "xpcom/com_ptr.hpp"
#include "xpcom/factory.hpp"
#include "xpcom/implements.hpp"
#include "xpcom/result.hpp"
#include "xpcom/slice.hpp"
#include "xpcom/uuid.hpp"

namespace xpcom {

// C ABI function signature used by dynamic plugin modules to instantiate components.
using ModuleCreateFn = Result(XPCOM_CALL*)(const IID& iid, void** out);
using ModuleLoadHookFn = Result(XPCOM_CALL*)(IComponentRegistrar* registrar);
using ModuleUnloadHookFn = void(XPCOM_CALL*)();

// C ABI descriptor for a single component exported by a dynamic library plugin.
struct ModuleClassEntry {
  CID cid;
  const char* class_name;
  const char* contract_id;
  ModuleCreateFn create_fn;
};

// C ABI module manifest returned by a plugin's `xpcom_get_module_descriptor` export.
struct ModuleDescriptor {
  uint32_t abi_version;
  uint32_t struct_size;
  const char* module_name;
  const ModuleClassEntry* entries;
  size_t entry_count;
  ModuleLoadHookFn on_load;
  ModuleUnloadHookFn on_unload;
};

static_assert(std::is_standard_layout_v<ModuleClassEntry>,
              "ModuleClassEntry must be standard-layout");
static_assert(std::is_standard_layout_v<ModuleDescriptor>,
              "ModuleDescriptor must be standard-layout");

// Symbol name looked up in dynamically loaded .so / .dll / .dylib plugins.
inline constexpr const char* kModuleEntrySymbol = "xpcom_get_module_descriptor";
using GetModuleDescriptorFn = const ModuleDescriptor*(XPCOM_CALL*)();

// Creates a new isolated ComponentManager instance (implements both IComponentManager
// and IComponentRegistrar). Useful for unit tests or sandboxed hosts.
XPCOM_API Result CreateComponentManager(IComponentManager** out) noexcept;

// Returns the process-wide default ComponentManager singleton (AddRef'd).
XPCOM_API Result GetGlobalComponentManager(IComponentManager** out) noexcept;

// Shuts down and releases the process-wide default ComponentManager singleton.
XPCOM_API Result ShutdownGlobalComponentManager() noexcept;

// ---------------------------------------------------------------------------
// Modern C++ convenience wrappers over IComponentManager / IComponentRegistrar
// ---------------------------------------------------------------------------

inline ComPtr<IComponentManager> CreateComponentManager() noexcept {
  ComPtr<IComponentManager> mgr;
  (void)CreateComponentManager(mgr.Put());
  return mgr;
}

inline ComPtr<IComponentManager> GetComponentManager() noexcept {
  ComPtr<IComponentManager> mgr;
  (void)GetGlobalComponentManager(mgr.Put());
  return mgr;
}

template <typename Impl>
Result RegisterClass(IComponentManager* mgr,
                     const CID& cid,
                     StringView class_name,
                     StringView contract_id = {}) noexcept {
  XPCOM_ENSURE_ARG_POINTER(mgr);
  ComPtr<IComponentRegistrar> registrar = QueryInterface<IComponentRegistrar>(mgr);
  if (!registrar) {
    return Result::ErrNoInterface;
  }
  ComPtr<IFactory> factory = MakeFactory<Impl>();
  return registrar->RegisterFactory(cid, class_name, contract_id, factory.Get());
}

template <typename Impl>
Result RegisterClass(const CID& cid,
                     StringView class_name,
                     StringView contract_id = {}) noexcept {
  ComPtr<IComponentManager> mgr = GetComponentManager();
  return RegisterClass<Impl>(mgr.Get(), cid, class_name, contract_id);
}

template <typename Interface>
ComPtr<Interface> CreateInstance(IComponentManager* mgr,
                                 const CID& cid,
                                 Result* out_result = nullptr) noexcept {
  ComPtr<Interface> obj;
  if (mgr == nullptr) {
    if (out_result != nullptr) *out_result = Result::ErrInvalidPointer;
    return obj;
  }
  const Result hr = mgr->CreateInstance(cid, InterfaceId<Interface>(), obj.PutVoid());
  if (out_result != nullptr) *out_result = hr;
  return obj;
}

template <typename Interface>
ComPtr<Interface> CreateInstance(IComponentManager* mgr,
                                 StringView contract_id,
                                 Result* out_result = nullptr) noexcept {
  ComPtr<Interface> obj;
  if (mgr == nullptr) {
    if (out_result != nullptr) *out_result = Result::ErrInvalidPointer;
    return obj;
  }
  const Result hr =
      mgr->CreateInstanceByContractId(contract_id, InterfaceId<Interface>(), obj.PutVoid());
  if (out_result != nullptr) *out_result = hr;
  return obj;
}

template <typename Interface>
ComPtr<Interface> CreateInstance(const CID& cid, Result* out_result = nullptr) noexcept {
  ComPtr<IComponentManager> mgr = GetComponentManager();
  return CreateInstance<Interface>(mgr.Get(), cid, out_result);
}

template <typename Interface>
ComPtr<Interface> CreateInstance(StringView contract_id,
                                 Result* out_result = nullptr) noexcept {
  ComPtr<IComponentManager> mgr = GetComponentManager();
  return CreateInstance<Interface>(mgr.Get(), contract_id, out_result);
}

template <typename Interface>
ComPtr<Interface> GetService(IComponentManager* mgr,
                             const CID& cid,
                             Result* out_result = nullptr) noexcept {
  ComPtr<Interface> obj;
  if (mgr == nullptr) {
    if (out_result != nullptr) *out_result = Result::ErrInvalidPointer;
    return obj;
  }
  const Result hr = mgr->GetService(cid, InterfaceId<Interface>(), obj.PutVoid());
  if (out_result != nullptr) *out_result = hr;
  return obj;
}

template <typename Interface>
ComPtr<Interface> GetService(IComponentManager* mgr,
                             StringView contract_id,
                             Result* out_result = nullptr) noexcept {
  ComPtr<Interface> obj;
  if (mgr == nullptr) {
    if (out_result != nullptr) *out_result = Result::ErrInvalidPointer;
    return obj;
  }
  const Result hr =
      mgr->GetServiceByContractId(contract_id, InterfaceId<Interface>(), obj.PutVoid());
  if (out_result != nullptr) *out_result = hr;
  return obj;
}

template <typename Interface>
ComPtr<Interface> GetService(const CID& cid, Result* out_result = nullptr) noexcept {
  ComPtr<IComponentManager> mgr = GetComponentManager();
  return GetService<Interface>(mgr.Get(), cid, out_result);
}

template <typename Interface>
ComPtr<Interface> GetService(StringView contract_id, Result* out_result = nullptr) noexcept {
  ComPtr<IComponentManager> mgr = GetComponentManager();
  return GetService<Interface>(mgr.Get(), contract_id, out_result);
}

namespace detail {

template <typename Impl>
Result XPCOM_CALL ModuleCreateTrampoline(const IID& iid, void** out) noexcept {
  if (out == nullptr) {
    return Result::ErrInvalidPointer;
  }
  *out = nullptr;
  try {
    ComPtr<Impl> obj = MakeCom<Impl>();
    return obj->QueryInterface(iid, out);
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

}  // namespace detail

}  // namespace xpcom

// ---------------------------------------------------------------------------
// Declarative plugin export macros (compile into a .so / .dll / .dylib)
// ---------------------------------------------------------------------------
// Usage:
//   XPCOM_BEGIN_MODULE("my.plugin")
//     XPCOM_MODULE_CLASS("11111111-...", MyImpl, "@my/component;1")
//   XPCOM_END_MODULE()

#define XPCOM_BEGIN_MODULE(ModuleNameLiteral)                                   \
  namespace {                                                                   \
  constexpr const char* kXpcomModuleName_ = ModuleNameLiteral;                  \
  const ::xpcom::ModuleClassEntry kXpcomModuleEntries_[] = {

#define XPCOM_MODULE_CLASS(CidLiteral, ImplClass, ContractIdLiteral)            \
    {::xpcom::Uuid::Parse(CidLiteral), #ImplClass, ContractIdLiteral,           \
     &::xpcom::detail::ModuleCreateTrampoline<ImplClass>},

#define XPCOM_END_MODULE_WITH_HOOKS(OnLoadFn, OnUnloadFn)                       \
  };                                                                            \
  const ::xpcom::ModuleDescriptor kXpcomModuleDescriptor_ = {                   \
      XPCOM_ABI_VERSION,                                                        \
      static_cast<uint32_t>(sizeof(::xpcom::ModuleDescriptor)),                 \
      kXpcomModuleName_,                                                        \
      kXpcomModuleEntries_,                                                     \
      sizeof(kXpcomModuleEntries_) / sizeof(kXpcomModuleEntries_[0]),           \
      OnLoadFn,                                                                 \
      OnUnloadFn,                                                               \
  };                                                                            \
  } /* anonymous namespace */                                                   \
  XPCOM_PLUGIN_EXPORT const ::xpcom::ModuleDescriptor* XPCOM_CALL               \
  xpcom_get_module_descriptor() {                                               \
    return &kXpcomModuleDescriptor_;                                            \
  }

#define XPCOM_END_MODULE() XPCOM_END_MODULE_WITH_HOOKS(nullptr, nullptr)
