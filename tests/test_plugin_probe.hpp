#pragma once

#include "xpcom/xpcom.hpp"

// Shared between test_components.cpp and test_plugin.cpp.
namespace testplugin {

// Reports which global component manager the plugin sees.
struct IGlobalManagerProbe : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IGlobalManagerProbe, xpcom::ISupports,
                          "99999999-9999-4999-8999-999999999999")
  XPCOM_METHOD(xpcom::Result) GetGlobalManager(xpcom::IComponentManager** out) = 0;
  // Same, but as seen by the plugin's load hook. Borrowed; for identity comparison only.
  XPCOM_METHOD(const void*) GlobalManagerDuringLoad() = 0;
};

}  // namespace testplugin
