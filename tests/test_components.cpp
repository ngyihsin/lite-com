#include <atomic>
#include <string>
#include <thread>

#include "test_harness.hpp"
#include "test_idl.hpp"
#include "test_plugin_bad_load.hpp"
#include "test_plugin_probe.hpp"
#include "xpcom/xpcom.hpp"

namespace {

struct ICounter : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(ICounter, xpcom::ISupports, "66666666-6666-4666-8666-666666666666")
  XPCOM_METHOD(int32_t) Next() = 0;
};

class CounterImpl final : public xpcom::Implements<CounterImpl, ICounter> {
 public:
  XPCOM_METHOD_IMPL(int32_t) Next() override {
    return ++value_;
  }

 private:
  std::atomic<int32_t> value_{0};
};

// Re-entrant service B that looks up service A from inside its own factory.
struct IDependentService : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IDependentService, xpcom::ISupports,
                          "77777777-7777-4777-8777-777777777777")
  XPCOM_METHOD(int32_t) NextFromDependency() = 0;
};

class DependentServiceImpl final
    : public xpcom::Implements<DependentServiceImpl, IDependentService> {
 public:
  explicit DependentServiceImpl(xpcom::ComPtr<ICounter> dep) : dep_(std::move(dep)) {}

  XPCOM_METHOD_IMPL(int32_t) NextFromDependency() override { return dep_->Next(); }

 private:
  xpcom::ComPtr<ICounter> dep_;
};

class HostValue final : public xpcom::Implements<HostValue, badload::IValue> {
 public:
  XPCOM_METHOD_IMPL(int32_t) Value() override { return 1; }
};

// Calls back into the component manager while being destroyed.
class CallbackOnDestroy final : public xpcom::Implements<CallbackOnDestroy, ICounter> {
 public:
  CallbackOnDestroy(xpcom::IComponentRegistrar* registrar, int* destroyed)
      : registrar_(registrar), destroyed_(destroyed) {}
  ~CallbackOnDestroy() override {
    (void)registrar_->IsContractIdRegistered("@test/counter;1");
    ++*destroyed_;
  }

  XPCOM_METHOD_IMPL(int32_t) Next() override { return 0; }

 private:
  xpcom::IComponentRegistrar* registrar_;
  int* destroyed_;
};

constexpr auto kCounterCid = xpcom::Uuid::Parse("10101010-2020-4030-8040-505050505050");
constexpr auto kDepCid = xpcom::Uuid::Parse("20202020-3030-4040-8050-606060606060");

}  // namespace

TEST_CASE(CreateInstanceAndGetServiceSingleton) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);

  EXPECT_EQ(xpcom::RegisterClass<CounterImpl>(cm.Get(), kCounterCid, "CounterImpl",
                                              "@test/counter;1"),
            xpcom::Result::Ok);

  auto reg = cm.As<xpcom::IComponentRegistrar>();
  ASSERT_TRUE(reg != nullptr);
  EXPECT_TRUE(reg->IsCidRegistered(kCounterCid));
  EXPECT_TRUE(reg->IsContractIdRegistered("@test/counter;1"));

  // CreateInstance creates fresh independent instances.
  auto c1 = xpcom::CreateInstance<ICounter>(cm.Get(), kCounterCid);
  auto c2 = xpcom::CreateInstance<ICounter>(cm.Get(), "@test/counter;1");
  ASSERT_TRUE(c1 != nullptr && c2 != nullptr);
  EXPECT_FALSE(xpcom::SameObject(c1, c2));
  EXPECT_EQ(c1->Next(), 1);
  EXPECT_EQ(c2->Next(), 1);

  // GetService returns the same cached singleton whether queried by CID or ContractID.
  auto s1 = xpcom::GetService<ICounter>(cm.Get(), kCounterCid);
  auto s2 = xpcom::GetService<ICounter>(cm.Get(), "@test/counter;1");
  ASSERT_TRUE(s1 != nullptr && s2 != nullptr);
  EXPECT_TRUE(xpcom::SameObject(s1, s2));
  EXPECT_EQ(s1->Next(), 1);
  EXPECT_EQ(s2->Next(), 2);

  // Unknown CID/ContractID returns ErrFactoryNotRegistered.
  xpcom::Result hr = xpcom::Result::Ok;
  auto missing = xpcom::CreateInstance<ICounter>(cm.Get(), "@test/missing;1", &hr);
  EXPECT_EQ(hr, xpcom::Result::ErrFactoryNotRegistered);
  EXPECT_TRUE(missing == nullptr);

  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(ReentrantGetServiceDoesNotDeadlock) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);

  EXPECT_EQ(xpcom::RegisterClass<CounterImpl>(cm.Get(), kCounterCid, "CounterImpl",
                                              "@test/counter;1"),
            xpcom::Result::Ok);

  auto reg = cm.As<xpcom::IComponentRegistrar>();
  auto dep_factory = xpcom::MakeFactory([cm_raw = cm.Get()](const xpcom::IID& iid,
                                                            void** out) -> xpcom::Result {
    auto counter = xpcom::GetService<ICounter>(cm_raw, "@test/counter;1");
    if (!counter) return xpcom::Result::ErrFailure;
    auto svc = xpcom::MakeCom<DependentServiceImpl>(std::move(counter));
    return svc->QueryInterface(iid, out);
  });

  EXPECT_EQ(reg->RegisterFactory(kDepCid, "DepSvc", "@test/dep;1", dep_factory.Get()),
            xpcom::Result::Ok);

  auto dep = xpcom::GetService<IDependentService>(cm.Get(), "@test/dep;1");
  ASSERT_TRUE(dep != nullptr);
  EXPECT_EQ(dep->NextFromDependency(), 1);
  EXPECT_EQ(dep->NextFromDependency(), 2);

  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(DynamicPluginModuleLoading) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);

  // Loading nonexistent library fails cleanly.
  EXPECT_EQ(cm->LoadModule("/nonexistent/lib_missing_plugin.so"),
            xpcom::Result::ErrModuleLoadFailed);

  // Load real compiled shared library plugin.
  EXPECT_EQ(cm->LoadModule(XPCOM_TEST_PLUGIN_PATH), xpcom::Result::Ok);
  // Idempotent reload succeeds cleanly.
  EXPECT_EQ(cm->LoadModule(XPCOM_TEST_PLUGIN_PATH), xpcom::Result::Ok);

  {
    auto echo = xpcom::CreateInstance<testidl::IEcho>(cm.Get(), "@xpcom-test/echo;1");
    ASSERT_TRUE(echo != nullptr);

    EXPECT_EQ(echo->SetTag("cross-so"), xpcom::Result::Ok);

    xpcom::ComPtr<xpcom::IBuffer> buf;
    EXPECT_EQ(echo->Echo("hello", buf.Put()), xpcom::Result::Ok);
    ASSERT_TRUE(buf != nullptr);
    EXPECT_EQ(buf->AsStdStringView(), "[cross-so] hello");

    // Query derived IDL interface across the shared library boundary.
    auto adv = echo.As<testidl::IAdvancedEcho>();
    ASSERT_TRUE(adv != nullptr);
    EXPECT_TRUE(xpcom::SameObject(echo, adv));

    xpcom::ComPtr<xpcom::IBuffer> rep;
    EXPECT_EQ(adv->EchoRepeated("ok", 3, rep.Put()), xpcom::Result::Ok);
    ASSERT_TRUE(rep != nullptr);
    EXPECT_EQ(rep->AsStdStringView(), "ok-ok-ok");

    // WeakPtr works across the shared library boundary too.
    auto weak = xpcom::MakeWeak<testidl::IEcho>(echo);
    auto locked = weak.Lock();
    ASSERT_TRUE(locked != nullptr);
    int32_t v = 5;
    EXPECT_EQ(locked->Bump(&v), xpcom::Result::Ok);
    EXPECT_EQ(v, 15);
  }

  // All plugin objects released before Shutdown unloads the shared library.
  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(ServiceDestructorMayCallManager) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);
  auto reg = cm.As<xpcom::IComponentRegistrar>();
  ASSERT_TRUE(reg != nullptr);

  int destroyed = 0;
  auto factory = xpcom::MakeFactory([&destroyed, raw = reg.Get()](const xpcom::IID& iid,
                                                                  void** out) {
    return xpcom::MakeCom<CallbackOnDestroy>(raw, &destroyed)->QueryInterface(iid, out);
  });
  auto register_and_cache = [&]() {
    EXPECT_EQ(reg->RegisterFactory(kCounterCid, "Callback", "@test/counter;1", factory.Get()),
              xpcom::Result::Ok);
    EXPECT_TRUE(xpcom::GetService<ICounter>(cm.Get(), kCounterCid) != nullptr);
  };

  // Each of these drops the manager's only reference to the cached service.
  register_and_cache();
  register_and_cache();  // Re-registering replaces the class.
  EXPECT_EQ(destroyed, 1);
  EXPECT_EQ(reg->UnregisterFactory(kCounterCid, nullptr), xpcom::Result::Ok);
  EXPECT_EQ(destroyed, 2);
  register_and_cache();
  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
  EXPECT_EQ(destroyed, 3);
}

TEST_CASE(FailedModuleLoadIsRolledBack) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);
  auto reg = cm.As<xpcom::IComponentRegistrar>();
  ASSERT_TRUE(reg != nullptr);

  EXPECT_EQ(cm->LoadModule(XPCOM_TEST_BAD_LOAD_PLUGIN_PATH), xpcom::Result::ErrAborted);

  // Neither the module table's class nor the one added by the load hook may remain.
  EXPECT_FALSE(reg->IsCidRegistered(badload::kTableCid));
  EXPECT_FALSE(reg->IsCidRegistered(badload::kHookCid));
  EXPECT_FALSE(reg->IsContractIdRegistered("@badload/table;1"));
  EXPECT_FALSE(reg->IsContractIdRegistered("@badload/hook;1"));
  xpcom::Result hr = xpcom::Result::Ok;
  EXPECT_TRUE(xpcom::GetService<badload::IValue>(cm.Get(), badload::kTableCid, &hr) == nullptr);
  EXPECT_EQ(hr, xpcom::Result::ErrFactoryNotRegistered);

  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(FailedModuleLoadRestoresReplacedClasses) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);
  auto reg = cm.As<xpcom::IComponentRegistrar>();
  ASSERT_TRUE(reg != nullptr);

  // The plugin replaces this class, and takes this contract ID from another class.
  EXPECT_EQ(xpcom::RegisterClass<HostValue>(cm.Get(), badload::kTableCid, "HostValue",
                                            "@host/table;1"),
            xpcom::Result::Ok);
  EXPECT_EQ(xpcom::RegisterClass<HostValue>(cm.Get(), kCounterCid, "HostValue",
                                            "@badload/hook;1"),
            xpcom::Result::Ok);
  auto before = xpcom::GetService<badload::IValue>(cm.Get(), badload::kTableCid);
  ASSERT_TRUE(before != nullptr);

  EXPECT_EQ(cm->LoadModule(XPCOM_TEST_BAD_LOAD_PLUGIN_PATH), xpcom::Result::ErrAborted);

  auto after = xpcom::GetService<badload::IValue>(cm.Get(), "@host/table;1");
  ASSERT_TRUE(after != nullptr);
  EXPECT_TRUE(xpcom::SameObject(before, after));
  auto hook = xpcom::CreateInstance<badload::IValue>(cm.Get(), "@badload/hook;1");
  ASSERT_TRUE(hook != nullptr);
  EXPECT_EQ(hook->Value(), 1);
  EXPECT_FALSE(reg->IsContractIdRegistered("@badload/table;1"));

  EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(FailedModuleLoadDoesNotRestoreStaleContractId) {
  // The plugin takes "@badload/hook;1" from this class, which then changes during the load.
  for (const bool unregister : {true, false}) {
    auto cm = xpcom::CreateComponentManager();
    ASSERT_TRUE(cm != nullptr);
    auto reg = cm.As<xpcom::IComponentRegistrar>();
    ASSERT_TRUE(reg != nullptr);
    EXPECT_EQ(xpcom::RegisterClass<HostValue>(cm.Get(), kCounterCid, "HostValue",
                                              "@badload/hook;1"),
              xpcom::Result::Ok);

    auto callback = xpcom::MakeFactory([&](const xpcom::IID&, void**) {
      // On another thread, so that this change is not part of the load being rolled back.
      std::thread([&]() {
        if (unregister) {
          EXPECT_EQ(reg->UnregisterFactory(kCounterCid, nullptr), xpcom::Result::Ok);
        } else {
          EXPECT_EQ(xpcom::RegisterClass<HostValue>(cm.Get(), kCounterCid, "HostValue",
                                                    "@host/moved;1"),
                    xpcom::Result::Ok);
        }
      }).join();
      return xpcom::Result::ErrFailure;
    });
    EXPECT_EQ(reg->RegisterFactory(badload::kHostCallbackCid, "Callback", {}, callback.Get()),
              xpcom::Result::Ok);

    EXPECT_EQ(cm->LoadModule(XPCOM_TEST_BAD_LOAD_PLUGIN_PATH), xpcom::Result::ErrAborted);
    EXPECT_FALSE(reg->IsContractIdRegistered("@badload/hook;1"));
    EXPECT_EQ(reg->IsContractIdRegistered("@host/moved;1"), !unregister);
    EXPECT_EQ(cm->Shutdown(), xpcom::Result::Ok);
  }
}

TEST_CASE(ShutdownDuringModuleLoadDoesNotDeadlock) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);
  EXPECT_EQ(xpcom::RegisterClass<HostValue>(cm.Get(), badload::kShutdownMarkerCid, "Marker"),
            xpcom::Result::Ok);
  EXPECT_EQ(cm->LoadModule(XPCOM_TEST_BAD_LOAD_PLUGIN_PATH), xpcom::Result::ErrShutdown);
}

TEST_CASE(PluginSeesHostGlobalManager) {
  auto global = xpcom::GetComponentManager();
  ASSERT_TRUE(global != nullptr);
  // Load through an isolated manager: the plugin must still get the global one, not this one.
  auto isolated = xpcom::CreateComponentManager();
  ASSERT_TRUE(isolated != nullptr);
  EXPECT_EQ(isolated->LoadModule(XPCOM_TEST_PLUGIN_PATH), xpcom::Result::Ok);
  {
    auto probe = xpcom::CreateInstance<testplugin::IGlobalManagerProbe>(
        isolated.Get(), "@xpcom-test/global-probe;1");
    ASSERT_TRUE(probe != nullptr);
    xpcom::ComPtr<xpcom::IComponentManager> seen;
    EXPECT_EQ(probe->GetGlobalManager(seen.Put()), xpcom::Result::Ok);
    EXPECT_TRUE(xpcom::SameObject(seen, global));
    EXPECT_TRUE(probe->GlobalManagerDuringLoad() == global.Get());
  }
  EXPECT_EQ(isolated->Shutdown(), xpcom::Result::Ok);
  EXPECT_TRUE(xpcom::SameObject(xpcom::GetComponentManager(), global));
  global.Reset();
  EXPECT_EQ(xpcom::ShutdownGlobalComponentManager(), xpcom::Result::Ok);
}

TEST_CASE(ReregisteringKeepsContractIdOwnedByAnotherClass) {
  auto cm = xpcom::CreateComponentManager();
  ASSERT_TRUE(cm != nullptr);
  auto add = [&](const xpcom::CID& cid, xpcom::StringView contract_id) {
    EXPECT_EQ(xpcom::RegisterClass<CounterImpl>(cm.Get(), cid, "Counter", contract_id),
              xpcom::Result::Ok);
  };
  add(kCounterCid, "@test/shared;1");
  add(kDepCid, "@test/shared;1");  // Takes the contract ID over.
  add(kCounterCid, "@test/own;1");

  auto by_contract = xpcom::GetService<ICounter>(cm.Get(), "@test/shared;1");
  auto by_cid = xpcom::GetService<ICounter>(cm.Get(), kDepCid);
  ASSERT_TRUE(by_contract != nullptr && by_cid != nullptr);
  EXPECT_TRUE(xpcom::SameObject(by_contract, by_cid));

  // A class re-registered under a new contract ID still gives up its own old one.
  add(kCounterCid, "@test/renamed;1");
  auto reg = cm.As<xpcom::IComponentRegistrar>();
  EXPECT_FALSE(reg->IsContractIdRegistered("@test/own;1"));
  EXPECT_TRUE(reg->IsContractIdRegistered("@test/renamed;1"));
}

int main() { return xpcom_test::RunAll("test_components"); }
