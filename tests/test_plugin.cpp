#include <atomic>
#include <string>

#include "test_idl.hpp"
#include "test_plugin_probe.hpp"
#include "xpcom/xpcom.hpp"

namespace {

class PluginEchoImpl final
    : public xpcom::ImplementsWeak<PluginEchoImpl, testidl::IAdvancedEcho> {
 public:
  XPCOM_METHOD_IMPL(xpcom::Result) GetEchoCount(uint32_t* out_value) const override {
    XPCOM_ENSURE_ARG_POINTER(out_value);
    *out_value = count_.load(std::memory_order_relaxed);
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) GetTag(xpcom::StringView* out_value) const override {
    XPCOM_ENSURE_ARG_POINTER(out_value);
    *out_value = xpcom::StringView(tag_);
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) SetTag(xpcom::StringView value) override {
    tag_ = value.ToString();
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) Echo(xpcom::StringView input,
                                        xpcom::IBuffer** output) override {
    XPCOM_ENSURE_ARG_POINTER(output);
    *output = nullptr;
    count_.fetch_add(1, std::memory_order_relaxed);
    std::string combined = "[" + tag_ + "] " + input.ToString();
    return xpcom::CreateStringBuffer(combined, output);
  }

  XPCOM_METHOD_IMPL(xpcom::Result) Bump(int32_t* value) override {
    XPCOM_ENSURE_ARG_POINTER(value);
    *value += 10;
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) EchoRepeated(xpcom::StringView input,
                                                uint32_t times,
                                                xpcom::IBuffer** output) override {
    XPCOM_ENSURE_ARG_POINTER(output);
    *output = nullptr;
    count_.fetch_add(1, std::memory_order_relaxed);
    std::string out;
    for (uint32_t i = 0; i < times; ++i) {
      if (i > 0) out += "-";
      out += input.ToString();
    }
    return xpcom::CreateStringBuffer(out, output);
  }

 private:
  std::string tag_ = "plugin";
  std::atomic<uint32_t> count_{0};
};

const void* g_global_manager_during_load = nullptr;

class GlobalManagerProbe final
    : public xpcom::Implements<GlobalManagerProbe, testplugin::IGlobalManagerProbe> {
 public:
  XPCOM_METHOD_IMPL(xpcom::Result) GetGlobalManager(xpcom::IComponentManager** out) override {
    return xpcom::GetGlobalComponentManager(out);
  }
  XPCOM_METHOD_IMPL(const void*) GlobalManagerDuringLoad() override {
    return g_global_manager_during_load;
  }
};

xpcom::Result XPCOM_CALL OnLoad(xpcom::IComponentRegistrar*) {
  g_global_manager_during_load = xpcom::GetComponentManager().Get();
  return xpcom::Result::Ok;
}

}  // namespace

XPCOM_BEGIN_MODULE("xpcom.test.plugin")
  XPCOM_MODULE_CLASS("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee",
                     PluginEchoImpl,
                     "@xpcom-test/echo;1")
  XPCOM_MODULE_CLASS("aaaaaaaa-bbbb-4ccc-8ddd-ffffffffffff",
                     GlobalManagerProbe,
                     "@xpcom-test/global-probe;1")
XPCOM_END_MODULE_WITH_HOOKS(&OnLoad, nullptr)
