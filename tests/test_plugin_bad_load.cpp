#include "test_plugin_bad_load.hpp"

namespace {

class PluginValue final : public xpcom::Implements<PluginValue, badload::IValue> {
 public:
  XPCOM_METHOD_IMPL(int32_t) Value() override { return 2; }
};

xpcom::IComponentRegistrar* g_registrar = nullptr;  // Borrowed; the host outlives the module.

xpcom::Result XPCOM_CALL OnLoad(xpcom::IComponentRegistrar* registrar) {
  g_registrar = registrar;
  if (registrar->IsCidRegistered(badload::kShutdownMarkerCid)) {
    auto manager = xpcom::QueryInterface<xpcom::IComponentManager>(registrar);
    return manager->Shutdown();
  }

  auto factory = xpcom::MakeFactory<PluginValue>();
  XPCOM_TRY(registrar->RegisterFactory(badload::kHookCid, "PluginValue", "@badload/hook;1",
                                       factory.Get()));
  // Cache a service from this module, which must not survive the failed load either.
  auto manager = xpcom::QueryInterface<xpcom::IComponentManager>(registrar);
  if (registrar->IsCidRegistered(badload::kHostCallbackCid)) {
    (void)xpcom::CreateInstance<xpcom::ISupports>(manager.Get(), badload::kHostCallbackCid);
  }
  auto service = xpcom::GetService<badload::IValue>(manager.Get(), badload::kTableCid);
  return service != nullptr ? xpcom::Result::ErrAborted : xpcom::Result::ErrUnexpected;
}

void XPCOM_CALL OnUnload() {
  // Calls back into the manager, so it must not be invoked with the manager's lock held.
  (void)g_registrar->IsCidRegistered(badload::kHookCid);
}

}  // namespace

XPCOM_BEGIN_MODULE("xpcom.test.bad_load")
  XPCOM_MODULE_CLASS("30303030-0000-4000-8000-000000000001", PluginValue, "@badload/table;1")
XPCOM_END_MODULE_WITH_HOOKS(&OnLoad, &OnUnload)
