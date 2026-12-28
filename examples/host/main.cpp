#include <iostream>

#include "greeter.hpp"
#include "xpcom/xpcom.hpp"

int main() {
  using namespace xpcom;

  // 1. Load a dynamic shared library (.so / .dll) plugin at runtime.
  ComPtr<IComponentManager> cm = GetComponentManager();
  const Result load_res = cm->LoadModule(XPCOM_DEMO_PLUGIN_PATH);
  if (Failed(load_res)) {
    std::cerr << "Failed to load plugin: " << ResultToString(load_res) << "\n";
    return 1;
  }

  // 2. Obtain a singleton service by ContractID (no link-time dependency on the plugin!).
  ComPtr<demo::IGreeter> greeter = GetService<demo::IGreeter>("@demo/greeter;1");
  if (!greeter) {
    std::cerr << "Failed to resolve @demo/greeter;1\n";
    return 1;
  }

  (void)greeter->SetPrefix("Welcome");

  ComPtr<IBuffer> msg;
  if (Succeeded(greeter->Greet("Minimal XPCOM", msg.Put()))) {
    std::cout << "[Plugin IGreeter] " << msg->AsStdStringView() << "\n";
  }

  // 3. QueryInterface to another interface on the SAME component across the DLL boundary.
  ComPtr<demo::ICalculator> calc = greeter.As<demo::ICalculator>();
  int64_t sum = 0;
  if (calc && Succeeded(calc->Add(21, 21, &sum))) {
    std::cout << "[Plugin ICalculator] 21 + 21 = " << sum
              << " (SameObject=" << std::boolalpha << SameObject(greeter, calc) << ")\n";
  }

  // 4. Thread-safe weak reference across the plugin boundary.
  WeakPtr<demo::IGreeter> weak_greeter = MakeWeak<demo::IGreeter>(greeter);

  // 5. Run tasks on a lightweight worker thread and wait synchronously.
  ComPtr<IThread> worker = CreateThread("demo-worker");
  (void)DispatchSync(worker, [&]() {
    if (auto locked = weak_greeter.Lock()) {
      ComPtr<IBuffer> reply;
      if (Succeeded(locked->Greet("Worker Thread", reply.Put()))) {
        std::cout << "[Worker Thread]   " << reply->AsStdStringView() << "\n";
      }
    }
  });

  uint32_t count = 0;
  (void)greeter->GetCallCount(&count);
  std::cout << "[Total Calls]     " << count << "\n";

  // 6. Clean teardown: drop references to plugin objects before shutting down manager.
  (void)worker->Shutdown();
  weak_greeter.Reset();
  calc.Reset();
  greeter.Reset();
  msg.Reset();
  cm.Reset();
  (void)ShutdownGlobalComponentManager();
  return 0;
}
