#include "xpcom/component_manager.hpp"

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace xpcom {

namespace {

// Wraps a C ABI ModuleCreateFn as an IFactory COM object.
class CCreateFnFactory final : public Implements<CCreateFnFactory, IFactory> {
 public:
  explicit CCreateFnFactory(ModuleCreateFn fn) noexcept : fn_(fn) {}

  XPCOM_METHOD_IMPL(Result) CreateInstance(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;
    if (fn_ == nullptr) {
      return Result::ErrNotInitialized;
    }
    return fn_(iid, out);
  }

 private:
  ModuleCreateFn fn_;
};

struct LoadedLibrary {
#if defined(_WIN32)
  HMODULE handle = nullptr;
#else
  void* handle = nullptr;
#endif
  std::string path;
  ModuleUnloadHookFn on_unload = nullptr;
};

void CloseLibraryHandle(LoadedLibrary& lib) noexcept {
  if (lib.on_unload != nullptr) {
    lib.on_unload();
    lib.on_unload = nullptr;
  }
  if (lib.handle != nullptr) {
#if defined(_WIN32)
    ::FreeLibrary(lib.handle);
#else
    ::dlclose(lib.handle);
#endif
    lib.handle = nullptr;
  }
}

class ComponentManagerImpl final
    : public Implements<ComponentManagerImpl, IComponentManager, IComponentRegistrar> {
 public:
  ~ComponentManagerImpl() override {
    (void)Shutdown();
  }

  // ---- IComponentRegistrar ----

  XPCOM_METHOD_IMPL(Result) RegisterFactory(const CID& cid,
                                            StringView class_name,
                                            StringView contract_id,
                                            IFactory* factory) override {
    if (cid.IsNull()) {
      return Result::ErrInvalidArg;
    }
    XPCOM_ENSURE_ARG_POINTER(factory);

    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) {
      return Result::ErrShutdown;
    }

    FactoryEntry entry;
    entry.cid = cid;
    entry.class_name = class_name.ToString();
    entry.contract_id = contract_id.ToString();
    entry.factory = factory;

    // If re-registering an existing CID, clean up any stale contract mapping first.
    auto existing = cid_map_.find(cid);
    if (existing != cid_map_.end()) {
      if (!existing->second.contract_id.empty()) {
        contract_map_.erase(existing->second.contract_id);
      }
      service_cache_.erase(cid);
    }

    cid_map_[cid] = std::move(entry);
    if (!contract_id.Empty()) {
      contract_map_[contract_id.ToString()] = cid;
    }
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(Result) UnregisterFactory(const CID& cid, IFactory* factory) override {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = cid_map_.find(cid);
    if (it == cid_map_.end()) {
      return Result::ErrNotFound;
    }
    if (factory != nullptr && it->second.factory.Get() != factory) {
      return Result::ErrInvalidArg;
    }
    if (!it->second.contract_id.empty()) {
      auto cit = contract_map_.find(it->second.contract_id);
      if (cit != contract_map_.end() && cit->second == cid) {
        contract_map_.erase(cit);
      }
    }
    service_cache_.erase(cid);
    cid_map_.erase(it);
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(bool) IsCidRegistered(const CID& cid) const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return cid_map_.find(cid) != cid_map_.end();
  }

  XPCOM_METHOD_IMPL(bool) IsContractIdRegistered(StringView contract_id) const override {
    if (contract_id.Empty()) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return contract_map_.find(contract_id.ToString()) != contract_map_.end();
  }

  // ---- IComponentManager ----

  XPCOM_METHOD_IMPL(Result) CreateInstance(const CID& cid,
                                           const IID& iid,
                                           void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;

    ComPtr<IFactory> factory;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      auto it = cid_map_.find(cid);
      if (it == cid_map_.end()) {
        return Result::ErrFactoryNotRegistered;
      }
      factory = it->second.factory;
    }

    // Invoke factory outside the lock so nested component creation cannot deadlock.
    return factory->CreateInstance(iid, out);
  }

  XPCOM_METHOD_IMPL(Result) CreateInstanceByContractId(StringView contract_id,
                                                       const IID& iid,
                                                       void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;
    if (contract_id.Empty()) {
      return Result::ErrInvalidArg;
    }

    CID cid{};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      auto it = contract_map_.find(contract_id.ToString());
      if (it == contract_map_.end()) {
        return Result::ErrFactoryNotRegistered;
      }
      cid = it->second;
    }

    return CreateInstance(cid, iid, out);
  }

  XPCOM_METHOD_IMPL(Result) GetService(const CID& cid,
                                       const IID& iid,
                                       void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;

    ComPtr<ISupports> cached;
    ComPtr<IFactory> factory;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      auto sit = service_cache_.find(cid);
      if (sit != service_cache_.end()) {
        cached = sit->second;
      } else {
        auto fit = cid_map_.find(cid);
        if (fit == cid_map_.end()) {
          return Result::ErrFactoryNotRegistered;
        }
        factory = fit->second.factory;
      }
    }

    if (cached) {
      return cached->QueryInterface(iid, out);
    }

    // Create the singleton outside the lock to prevent re-entrant service deadlocks.
    ComPtr<ISupports> created;
    const Result hr = factory->CreateInstance(InterfaceId<ISupports>(), created.PutVoid());
    if (Failed(hr)) {
      return hr;
    }

    ComPtr<ISupports> canonical;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      auto [it, inserted] = service_cache_.emplace(cid, created);
      canonical = it->second;
    }

    return canonical->QueryInterface(iid, out);
  }

  XPCOM_METHOD_IMPL(Result) GetServiceByContractId(StringView contract_id,
                                                   const IID& iid,
                                                   void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;
    if (contract_id.Empty()) {
      return Result::ErrInvalidArg;
    }

    CID cid{};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      auto it = contract_map_.find(contract_id.ToString());
      if (it == contract_map_.end()) {
        return Result::ErrFactoryNotRegistered;
      }
      cid = it->second;
    }

    return GetService(cid, iid, out);
  }

  XPCOM_METHOD_IMPL(Result) LoadModule(StringView library_path) override {
    if (library_path.Empty()) {
      return Result::ErrInvalidArg;
    }
    const std::string path = library_path.ToString();

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::ErrShutdown;
      }
      for (const auto& lib : loaded_libraries_) {
        if (lib.path == path) {
          return Result::Ok;
        }
      }
    }

    LoadedLibrary lib;
    lib.path = path;

#if defined(_WIN32)
    lib.handle = ::LoadLibraryA(path.c_str());
    if (lib.handle == nullptr) {
      return Result::ErrModuleLoadFailed;
    }
    auto get_desc = reinterpret_cast<GetModuleDescriptorFn>(
        ::GetProcAddress(lib.handle, kModuleEntrySymbol));
#else
    lib.handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (lib.handle == nullptr) {
      return Result::ErrModuleLoadFailed;
    }
    auto get_desc = reinterpret_cast<GetModuleDescriptorFn>(
        ::dlsym(lib.handle, kModuleEntrySymbol));
#endif

    if (get_desc == nullptr) {
      CloseLibraryHandle(lib);
      return Result::ErrModuleLoadFailed;
    }

    const ModuleDescriptor* desc = get_desc();
    if (desc == nullptr) {
      CloseLibraryHandle(lib);
      return Result::ErrModuleLoadFailed;
    }

    if (desc->abi_version != XPCOM_ABI_VERSION ||
        desc->struct_size != sizeof(ModuleDescriptor)) {
      CloseLibraryHandle(lib);
      return Result::ErrAbiMismatch;
    }

    for (size_t i = 0; i < desc->entry_count; ++i) {
      const ModuleClassEntry& entry = desc->entries[i];
      if (entry.cid.IsNull() || entry.create_fn == nullptr) {
        continue;
      }
      ComPtr<IFactory> factory = MakeComAs<IFactory, CCreateFnFactory>(entry.create_fn);
      const Result hr = RegisterFactory(
          entry.cid,
          entry.class_name != nullptr ? StringView(entry.class_name) : StringView(),
          entry.contract_id != nullptr ? StringView(entry.contract_id) : StringView(),
          factory.Get());
      if (Failed(hr)) {
        CloseLibraryHandle(lib);
        return hr;
      }
    }

    if (desc->on_load != nullptr) {
      const Result hr = desc->on_load(static_cast<IComponentRegistrar*>(this));
      if (Failed(hr)) {
        CloseLibraryHandle(lib);
        return hr;
      }
    }

    lib.on_unload = desc->on_unload;

    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) {
      CloseLibraryHandle(lib);
      return Result::ErrShutdown;
    }
    loaded_libraries_.push_back(std::move(lib));
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(Result) Shutdown() override {
    std::unordered_map<CID, ComPtr<ISupports>> services_to_release;
    std::unordered_map<CID, FactoryEntry> factories_to_release;
    std::vector<LoadedLibrary> libs_to_unload;

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutdown_) {
        return Result::Ok;
      }
      shutdown_ = true;
      services_to_release.swap(service_cache_);
      factories_to_release.swap(cid_map_);
      contract_map_.clear();
      libs_to_unload.swap(loaded_libraries_);
    }

    // Release all services and factories BEFORE unloading dynamic libraries!
    services_to_release.clear();
    factories_to_release.clear();

    // Unload plugins in reverse order of loading.
    for (auto it = libs_to_unload.rbegin(); it != libs_to_unload.rend(); ++it) {
      CloseLibraryHandle(*it);
    }

    return Result::Ok;
  }

 private:
  struct FactoryEntry {
    CID cid;
    std::string class_name;
    std::string contract_id;
    ComPtr<IFactory> factory;
  };

  mutable std::mutex mutex_;
  bool shutdown_ = false;
  std::unordered_map<CID, FactoryEntry> cid_map_;
  std::unordered_map<std::string, CID> contract_map_;
  std::unordered_map<CID, ComPtr<ISupports>> service_cache_;
  std::vector<LoadedLibrary> loaded_libraries_;
};

std::mutex& GlobalManagerMutex() {
  static std::mutex m;
  return m;
}

ComPtr<IComponentManager>& GlobalManagerSlot() {
  static ComPtr<IComponentManager> slot;
  return slot;
}

}  // namespace

Result CreateComponentManager(IComponentManager** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  try {
    ComPtr<IComponentManager> mgr = MakeComAs<IComponentManager, ComponentManagerImpl>();
    *out = mgr.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

Result GetGlobalComponentManager(IComponentManager** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  try {
    std::lock_guard<std::mutex> lock(GlobalManagerMutex());
    auto& slot = GlobalManagerSlot();
    if (!slot) {
      slot = MakeComAs<IComponentManager, ComponentManagerImpl>();
    }
    ComPtr<IComponentManager> copy = slot;
    *out = copy.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

Result ShutdownGlobalComponentManager() noexcept {
  ComPtr<IComponentManager> mgr;
  {
    std::lock_guard<std::mutex> lock(GlobalManagerMutex());
    mgr.Swap(GlobalManagerSlot());
  }
  if (mgr) {
    return mgr->Shutdown();
  }
  return Result::Ok;
}

}  // namespace xpcom
