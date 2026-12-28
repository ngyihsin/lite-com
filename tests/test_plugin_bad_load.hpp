#pragma once

#include "xpcom/xpcom.hpp"

// Shared between test_components.cpp and test_plugin_bad_load.cpp.
namespace badload {

struct IValue : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IValue, xpcom::ISupports, "88888888-8888-4888-8888-888888888888")
  XPCOM_METHOD(int32_t) Value() = 0;
};

// Declared in the plugin's module table.
inline constexpr auto kTableCid = xpcom::Uuid::Parse("30303030-0000-4000-8000-000000000001");
// Registered by the plugin's load hook.
inline constexpr auto kHookCid = xpcom::Uuid::Parse("30303030-0000-4000-8000-000000000002");
// If the host registers this class, the load hook shuts the manager down and succeeds;
// otherwise the hook fails.
inline constexpr auto kShutdownMarkerCid =
    xpcom::Uuid::Parse("30303030-0000-4000-8000-000000000003");

}  // namespace badload
