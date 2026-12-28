# lite-com — Minimal XPCOM (Modern C++17)

A streamlined, zero-dependency, ABI-stable C++17 re-implementation of XPCOM's core component model. It keeps the practical advantages of COM/XPCOM — binary-stable interfaces, intrusive reference counting, `QueryInterface`, decoupled plugins/services, weak references, IDL codegen, and event loops — without Gecko's heavy legacy stack (NSPR, MFBT, SpiderMonkey/XPConnect, Cycle Collector, XPT typelibs).

## What Was Simplified vs. Full Gecko XPCOM

| Area | Full Gecko XPCOM | lite-com (This Repo) |
| :--- | :--- | :--- |
| Dependencies | NSPR, MFBT, mozglue, Gecko build system | C++17 STL only (+ Python 3 stdlib for optional `.xpidl` codegen) |
| Implementing Interfaces | Multi-line `NS_DECL_ISUPPORTS` + `NS_IMPL_ISUPPORTS` + interface map macros | Single CRTP base `xpcom::Implements<Self, IFoo, IBar>` with automatic base-chain `QueryInterface` |
| Weak References | Single-threaded `nsSupportsWeakReference` | Lock-free, thread-safe `xpcom::ImplementsWeak<...>` + `xpcom::WeakPtr<T>` |
| Dynamic Plugins | Multi-table `NSModule` + chrome manifests | Single `XPCOM_BEGIN_MODULE` / `XPCOM_MODULE_CLASS` / `XPCOM_END_MODULE` block + ABI version check |
| Strings & Buffers | Dozens of `nsA*String` / `nsTSubstring` classes | POD `xpcom::StringView`, `xpcom::ByteSlice`, and cross-DLL `xpcom::IBuffer` |
| IDL Compiler | PLY-based XPIDL + binary XPT + JS bindings | Single zero-dependency `tools/xpidl_gen.py` + `xpcom_generate_idl()` CMake helper |
| Threading | Complex `nsThreadManager` / `TaskQueue` / NSPR locks | Compact `IRunnable`, `IEventTarget`, `IThread`, `IEventLoop`, plus lambda helpers (`Dispatch`, `DispatchSync`, `DispatchDelayed`) |

## Architecture

```
include/xpcom/
├── xpcom.hpp              # Umbrella header
├── abi.hpp                # XPCOM_CALL, XPCOM_METHOD, export macros, ABI version
├── result.hpp             # xpcom::Result (HRESULT/nsresult-style int32_t) + XPCOM_TRY
├── uuid.hpp               # 16-byte POD Uuid/IID/CID + constexpr Uuid::Parse("...")
├── slice.hpp              # ABI-safe StringView, ByteSlice, MutableByteSlice, IBuffer
├── supports.hpp           # xpcom::ISupports + XPCOM_DECLARE_INTERFACE
├── com_ptr.hpp            # xpcom::ComPtr<T>, QueryInterface<To>(), SameObject()
├── weak_ref.hpp           # IWeakReference, ISupportsWeakReference, WeakPtr<T>
├── implements.hpp         # Implements<...> and ImplementsWeak<...> CRTP mixins
├── factory.hpp            # IFactory, GenericFactory, FunctionFactory, IComponentManager
├── component_manager.hpp  # CreateInstance / GetService / dynamic plugin loader + export macros
└── thread.hpp             # IRunnable, IEventTarget, IThread, IEventLoop, lambda dispatch helpers
```

## Quick Start

### 1. Build & Run Tests

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/xpcom_demo_host
```

### 2. Define an Interface (Pure C++ or `.xpidl`)

**Option A — Pure C++ header (no codegen required):**

```cpp
#include "xpcom/xpcom.hpp"

struct IGreeter : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IGreeter, xpcom::ISupports,
                          "a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d")
  XPCOM_METHOD(xpcom::Result) Greet(xpcom::StringView name, xpcom::IBuffer** out) = 0;
};
```

**Option B — `.xpidl` + CMake `xpcom_generate_idl()`:**

```idl
module demo;

[uuid("a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d")]
interface IGreeter : ISupports {
  Result Greet(in StringView name, out IBuffer* greeting);
};
```

To use interfaces from another file, add `import "other.xpidl";`. It becomes an include of the generated `other.hpp`, so pass both files to `xpcom_generate_idl()`.

```cmake
xpcom_generate_idl(
  TARGET my_idl
  IDLS idl/greeter.xpidl
)
target_link_libraries(my_app PRIVATE my_idl)
```

### 3. Implement & Export as a Dynamic Plugin (`.so` / `.dll`)

```cpp
class GreeterImpl final : public xpcom::ImplementsWeak<GreeterImpl, demo::IGreeter> {
 public:
  XPCOM_METHOD_IMPL(xpcom::Result) Greet(xpcom::StringView name,
                                         xpcom::IBuffer** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    return xpcom::CreateStringBuffer("Hello, " + name.ToString() + "!", out);
  }
};

XPCOM_BEGIN_MODULE("demo.greeter")
  XPCOM_MODULE_CLASS("11111111-2222-4333-8444-555555555555", GreeterImpl, "@demo/greeter;1")
XPCOM_END_MODULE()
```

### 4. Consume in Another C++ Project (CMake `FetchContent` or `find_package`)

**Via `FetchContent`:**

```cmake
include(FetchContent)
FetchContent_Declare(
  xpcom
  GIT_REPOSITORY https://github.com/ngyihsin/lite-com.git
  GIT_TAG main
)
FetchContent_MakeAvailable(xpcom)

target_link_libraries(your_target PRIVATE xpcom::xpcom)
```

**Via `cmake --install` + `find_package`:**

```bash
cmake --install build --prefix /path/to/prefix
```

```cmake
find_package(XPCOM REQUIRED)
target_link_libraries(your_target PRIVATE xpcom::xpcom)
```

## ABI Safety Guidelines for Cross-DLL Plugins

- Interface methods must never throw C++ exceptions across module boundaries (return `xpcom::Result`).
- Pass borrowed strings/bytes using `xpcom::StringView` / `xpcom::ByteSlice` rather than `std::string` / `std::vector`.
- Return dynamically allocated data via `xpcom::IBuffer**` (`xpcom::CreateStringBuffer` / `xpcom::CreateBuffer`) so memory is freed by the module that allocated it.
- Inside a plugin, `GetComponentManager()` returns the host's global manager, whether xpcom is linked statically or shared. It is available from the load hook onwards, not in static initializers.
- Release all `ComPtr` / `WeakPtr` handles to plugin objects before calling `ComponentManager::Shutdown()`.
