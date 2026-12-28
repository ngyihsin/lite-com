// The generated header must compile on its own, so include nothing before it.
#include "test_factory_types.hpp"

#include <type_traits>

static_assert(std::is_same_v<decltype(&testidl::IFactoryHolder::GetManager),
                             xpcom::Result (XPCOM_CALL testidl::IFactoryHolder::*)(
                                 xpcom::IComponentManager**)>);
