// The generated header must compile on its own, so include nothing before it.
#include "test_weak_types.hpp"

#include <type_traits>

static_assert(std::is_base_of_v<xpcom::ISupportsWeakReference, testidl::IWeakHolder>);
