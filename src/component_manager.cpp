#include "xpcom/component_manager.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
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

void* FindSymbol(const LoadedLibrary& lib, const char* name) noexcept {
#if defined(_WIN32)
  return reinterpret_cast<void*>(::GetProcAddress(lib.handle, name));
#else
  return ::dlsym(lib.handle, name);
#endif
}

// Global-manager functions modules loaded by this copy of the library should use.
const HostApi* RootHostApi() noexcept;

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

    // Declared before the lock: anything displaced below is released only after the lock is
    // dropped, because component destructors may call back into this manager.
    Registration reg;
    reg.cid = cid;
    reg.factory = factory;
    reg.contract_id = contract_id.ToString();

    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) {
      return Result::ErrShutdown;
    }

    FactoryEntry entry;
    entry.cid = cid;
    entry.class_name = class_name.ToString();
    entry.contract_id = reg.contract_id;
    entry.factory = factory;

    // If re-registering an existing CID, clean up any stale contract mapping first.
    auto existing = cid_map_.find(cid);
    if (existing != cid_map_.end()) {
      if (!existing->second.contract_id.empty()) {
        auto cit = contract_map_.find(existing->second.contract_id);
        // The contract ID may since have been taken over by another class; leave it then.
        if (cit != contract_map_.end() && cit->second == cid) {
          reg.erased_previous_contract = true;
          contract_map_.erase(cit);
        }
      }
      reg.previous_service = TakeServiceLocked(cid);
      reg.previous = std::move(existing->second);
      existing->second = std::move(entry);
    } else {
      cid_map_.emplace(cid, std::move(entry));
    }

    if (!reg.contract_id.empty()) {
      auto cit = contract_map_.find(reg.contract_id);
      if (cit != contract_map_.end()) {
        reg.replaced_contract_owner = cit->second;
        cit->second = cid;
      } else {
        contract_map_.emplace(reg.contract_id, cid);
      }
    }

    // Registrations made while this thread is loading a module are undone if the load fails.
    if (ModuleRegistrationScope* scope = CurrentScopeLocked()) {
      scope->registrations.push_back(std::move(reg));
    }
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(Result) UnregisterFactory(const CID& cid, IFactory* factory) override {
    // Declared before the lock so both are released after it (see RegisterFactory).
    FactoryEntry removed;
    ComPtr<ISupports> removed_service;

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
    removed_service = TakeServiceLocked(cid);
    removed = std::move(it->second);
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
#else
    lib.handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (lib.handle == nullptr) {
      return Result::ErrModuleLoadFailed;
    }
#endif

    auto get_desc = reinterpret_cast<GetModuleDescriptorFn>(FindSymbol(lib, kModuleEntrySymbol));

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

    // A module statically linked to xpcom has its own copy of the global manager; point it at
    // ours before any of its code runs. Modules built before this symbol existed lack it.
    if (auto set_host_api =
            reinterpret_cast<SetHostApiFn>(FindSymbol(lib, kModuleSetHostApiSymbol))) {
      set_host_api(RootHostApi());
    }

    // On failure this has already undone every registration, so nothing refers to the library.
    const Result hr = RegisterModule(*desc);
    if (Failed(hr)) {
      CloseLibraryHandle(lib);
      return hr;
    }

    lib.on_unload = desc->on_unload;

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!shutdown_) {
        loaded_libraries_.push_back(std::move(lib));
        return Result::Ok;
      }
    }

    // Shut down while loading. Close outside the lock: on_unload may call into this manager.
    CloseLibraryHandle(lib);
    return Result::ErrShutdown;
  }

  XPCOM_METHOD_IMPL(Result) Shutdown() override {
    std::unordered_map<CID, ComPtr<ISupports>> services_to_release;
    std::unordered_map<CID, FactoryEntry> factories_to_release;
    std::vector<Registration> registrations_to_release;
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
      // Loads still in progress may hold displaced objects from the libraries unloaded below.
      for (ModuleRegistrationScope* scope : active_scopes_) {
        std::move(scope->registrations.begin(), scope->registrations.end(),
                  std::back_inserter(registrations_to_release));
        scope->registrations.clear();
      }
      libs_to_unload.swap(loaded_libraries_);
    }

    // Release all services and factories BEFORE unloading dynamic libraries!
    services_to_release.clear();
    factories_to_release.clear();
    registrations_to_release.clear();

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

  // One successful RegisterFactory call, with whatever it displaced.
  struct Registration {
    CID cid;
    ComPtr<IFactory> factory;
    std::string contract_id;
    std::optional<FactoryEntry> previous;
    ComPtr<ISupports> previous_service;
    bool erased_previous_contract = false;       // `previous->contract_id` mapped to `cid`.
    std::optional<CID> replaced_contract_owner;  // Former owner of `contract_id`.
  };

  // Records the registrations made by the current thread while it loads a module, and undoes
  // them on destruction unless committed.
  struct ModuleRegistrationScope {
    explicit ModuleRegistrationScope(ComponentManagerImpl& owner)
        : manager(owner), thread_id(std::this_thread::get_id()) {
      std::lock_guard<std::mutex> lock(manager.mutex_);
      manager.active_scopes_.push_back(this);
    }

    ~ModuleRegistrationScope() {
      // `released` and `registrations` are both destroyed after the lock is dropped.
      std::vector<ComPtr<ISupports>> released;
      std::lock_guard<std::mutex> lock(manager.mutex_);
      auto& scopes = manager.active_scopes_;
      scopes.erase(std::remove(scopes.begin(), scopes.end(), this), scopes.end());
      if (!committed) {
        for (auto it = registrations.rbegin(); it != registrations.rend(); ++it) {
          manager.UndoRegistrationLocked(*it, released);
        }
      }
    }

    ModuleRegistrationScope(const ModuleRegistrationScope&) = delete;
    ModuleRegistrationScope& operator=(const ModuleRegistrationScope&) = delete;

    ComponentManagerImpl& manager;
    std::thread::id thread_id;
    std::vector<Registration> registrations;
    bool committed = false;
  };

  // Registers a module's classes and runs its load hook; all or nothing.
  Result RegisterModule(const ModuleDescriptor& desc) {
    ModuleRegistrationScope scope(*this);

    for (size_t i = 0; i < desc.entry_count; ++i) {
      const ModuleClassEntry& entry = desc.entries[i];
      if (entry.cid.IsNull() || entry.create_fn == nullptr) {
        continue;
      }
      ComPtr<IFactory> factory = MakeComAs<IFactory, CCreateFnFactory>(entry.create_fn);
      XPCOM_TRY(RegisterFactory(
          entry.cid,
          entry.class_name != nullptr ? StringView(entry.class_name) : StringView(),
          entry.contract_id != nullptr ? StringView(entry.contract_id) : StringView(),
          factory.Get()));
    }

    if (desc.on_load != nullptr) {
      XPCOM_TRY(desc.on_load(static_cast<IComponentRegistrar*>(this)));
    }

    scope.committed = true;
    return Result::Ok;
  }

  // Innermost module load running on this thread, if any.
  ModuleRegistrationScope* CurrentScopeLocked() const {
    const std::thread::id self = std::this_thread::get_id();
    for (auto it = active_scopes_.rbegin(); it != active_scopes_.rend(); ++it) {
      if ((*it)->thread_id == self) {
        return *it;
      }
    }
    return nullptr;
  }

  // Removes a cached service and hands it to the caller to release outside the lock.
  ComPtr<ISupports> TakeServiceLocked(const CID& cid) {
    ComPtr<ISupports> service;
    auto it = service_cache_.find(cid);
    if (it != service_cache_.end()) {
      service = std::move(it->second);
      service_cache_.erase(it);
    }
    return service;
  }

  void UndoRegistrationLocked(Registration& reg, std::vector<ComPtr<ISupports>>& released) {
    auto it = cid_map_.find(reg.cid);
    if (it == cid_map_.end() || it->second.factory != reg.factory) {
      return;  // Since unregistered or replaced by someone else.
    }

    if (!reg.contract_id.empty()) {
      auto cit = contract_map_.find(reg.contract_id);
      if (cit != contract_map_.end() && cit->second == reg.cid) {
        // Give the contract ID back only if its former owner still claims it: that class may
        // have been unregistered or moved to another contract ID during the load.
        const auto owner = reg.replaced_contract_owner
                               ? cid_map_.find(*reg.replaced_contract_owner)
                               : cid_map_.end();
        if (owner != cid_map_.end() && owner->second.contract_id == reg.contract_id) {
          cit->second = owner->first;
        } else {
          contract_map_.erase(cit);
        }
      }
    }

    // `reg.factory` still holds the factory, so replacing the entry destroys nothing here.
    released.push_back(TakeServiceLocked(reg.cid));
    if (!reg.previous) {
      cid_map_.erase(it);
      return;
    }
    if (reg.erased_previous_contract) {
      contract_map_.emplace(reg.previous->contract_id, reg.cid);
    }
    it->second = std::move(*reg.previous);
    if (reg.previous_service) {
      service_cache_.emplace(reg.cid, std::move(reg.previous_service));
    }
  }

  mutable std::mutex mutex_;
  bool shutdown_ = false;
  std::unordered_map<CID, FactoryEntry> cid_map_;
  std::unordered_map<std::string, CID> contract_map_;
  std::unordered_map<CID, ComPtr<ISupports>> service_cache_;
  std::vector<LoadedLibrary> loaded_libraries_;
  std::vector<ModuleRegistrationScope*> active_scopes_;
};

std::mutex& GlobalManagerMutex() {
  static std::mutex m;
  return m;
}

ComPtr<IComponentManager>& GlobalManagerSlot() {
  static ComPtr<IComponentManager> slot;
  return slot;
}

// Host functions installed into this copy of the library, or null if it is the host's own.
std::atomic<const HostApi*> g_host_api{nullptr};

Result XPCOM_CALL GetLocalGlobalManager(IComponentManager** out) noexcept {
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

Result XPCOM_CALL ShutdownLocalGlobalManager() noexcept {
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

constexpr HostApi kLocalHostApi = {static_cast<uint32_t>(sizeof(HostApi)),
                                   &GetLocalGlobalManager,
                                   &ShutdownLocalGlobalManager};

// Always the outermost host's functions, so chains of modules cannot form a cycle.
const HostApi* RootHostApi() noexcept {
  const HostApi* host = g_host_api.load(std::memory_order_acquire);
  return host != nullptr ? host : &kLocalHostApi;
}

}  // namespace

namespace detail {

void InstallHostApi(const HostApi* host) noexcept {
  // Size of the original struct. Hosts may be older or newer than this module, so check the
  // host's `struct_size` again before using any field appended later.
  constexpr size_t kMinSize = offsetof(HostApi, shutdown_global_manager) +
                              sizeof(HostApi::shutdown_global_manager);
  if (host == nullptr || host->struct_size < kMinSize) {
    return;
  }
  // When the module shares the host's copy of the library there is nothing to redirect.
  if (host != &kLocalHostApi) {
    g_host_api.store(host, std::memory_order_release);
  }
}

}  // namespace detail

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
  return RootHostApi()->get_global_manager(out);
}

Result ShutdownGlobalComponentManager() noexcept {
  return RootHostApi()->shutdown_global_manager();
}

}  // namespace xpcom
