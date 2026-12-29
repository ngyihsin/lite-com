#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "test_harness.hpp"
#include "xpcom/xpcom.hpp"

TEST_CASE(WorkerThreadFifoAndDispatchSync) {
  auto thread = xpcom::CreateThread("unit-worker");
  ASSERT_TRUE(thread != nullptr);
  EXPECT_TRUE(thread->IsRunning());
  EXPECT_FALSE(thread->IsOnCurrentThread());

  std::vector<int> order;
  std::mutex order_mu;

  for (int i = 1; i <= 5; ++i) {
    EXPECT_EQ(xpcom::Dispatch(thread, [&, i]() {
      EXPECT_TRUE(thread->IsOnCurrentThread());
      std::lock_guard<std::mutex> lock(order_mu);
      order.push_back(i);
    }),
              xpcom::Result::Ok);
  }

  // DispatchSync waits for all prior FIFO tasks and executes on the worker.
  bool ran_nested = false;
  EXPECT_EQ(xpcom::DispatchSync(thread, [&]() -> xpcom::Result {
    EXPECT_TRUE(thread->IsOnCurrentThread());
    // Re-entrant DispatchSync on the same thread must execute inline (no deadlock!).
    XPCOM_TRY(xpcom::DispatchSync(thread, [&]() { ran_nested = true; }));
    // Self-shutdown must be rejected safely.
    EXPECT_EQ(thread->Shutdown(), xpcom::Result::ErrInvalidArg);
    return xpcom::Result::Ok;
  }),
            xpcom::Result::Ok);

  EXPECT_TRUE(ran_nested);
  EXPECT_EQ(order.size(), 5u);
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(order[static_cast<size_t>(i)], i + 1);
  }

  EXPECT_EQ(thread->Shutdown(), xpcom::Result::Ok);
  EXPECT_FALSE(thread->IsRunning());

  // Dispatching after Shutdown returns ErrShutdown.
  EXPECT_EQ(xpcom::Dispatch(thread, []() {}), xpcom::Result::ErrShutdown);
}

TEST_CASE(WorkerThreadDelayedDispatch) {
  auto thread = xpcom::CreateThread("timer-worker");
  ASSERT_TRUE(thread != nullptr);

  std::vector<int> seq;
  std::mutex mu;
  std::atomic<int> done_count{0};

  const auto t0 = std::chrono::steady_clock::now();

  EXPECT_EQ(xpcom::DispatchDelayed(thread, 40, [&]() {
    std::lock_guard<std::mutex> lock(mu);
    seq.push_back(2);
    done_count.fetch_add(1, std::memory_order_release);
  }),
            xpcom::Result::Ok);

  EXPECT_EQ(xpcom::DispatchDelayed(thread, 10, [&]() {
    std::lock_guard<std::mutex> lock(mu);
    seq.push_back(1);
    done_count.fetch_add(1, std::memory_order_release);
  }),
            xpcom::Result::Ok);

  // Wait up to 1 second for both delayed tasks to fire.
  while (done_count.load(std::memory_order_acquire) < 2) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();

  EXPECT_EQ(seq.size(), 2u);
  EXPECT_EQ(seq[0], 1);
  EXPECT_EQ(seq[1], 2);
  EXPECT_TRUE(elapsed_ms >= 35);

  EXPECT_EQ(thread->Shutdown(), xpcom::Result::Ok);
}

TEST_CASE(PumpableEventLoop) {
  auto loop = xpcom::CreateEventLoop();
  ASSERT_TRUE(loop != nullptr);
  EXPECT_TRUE(loop->IsOnCurrentThread());

  bool processed = true;
  EXPECT_EQ(loop->ProcessNextEvent(false, &processed), xpcom::Result::Ok);
  EXPECT_FALSE(processed);

  std::atomic<int> sum{0};
  std::thread producer([loop, &sum]() {
    EXPECT_FALSE(loop->IsOnCurrentThread());
    (void)xpcom::Dispatch(loop, [&sum]() { sum.fetch_add(10); });
    (void)xpcom::Dispatch(loop, [&sum]() { sum.fetch_add(32); });
    (void)xpcom::Dispatch(loop, [loop]() { (void)loop->Quit(); });
  });

  EXPECT_EQ(loop->RunLoop(), xpcom::Result::Ok);
  producer.join();

  EXPECT_EQ(sum.load(), 42);
}

namespace {

// Dispatches to a thread when destroyed, like a component posting its own cleanup.
struct DispatchOnDestroy {
  xpcom::ComPtr<xpcom::IThread> target;
  xpcom::Result* result;

  DispatchOnDestroy(xpcom::ComPtr<xpcom::IThread> t, xpcom::Result* r)
      : target(std::move(t)), result(r) {}
  DispatchOnDestroy(DispatchOnDestroy&&) = default;
  ~DispatchOnDestroy() {
    if (target) {
      *result = xpcom::Dispatch(target, []() {});
    }
  }
};

std::atomic<bool> g_detached_worker_exited{false};

struct SetOnThreadExit {
  std::atomic<bool>* flag = nullptr;
  ~SetOnThreadExit() {
    if (flag != nullptr) {
      flag->store(true);
    }
  }
};

}  // namespace

TEST_CASE(DroppedDelayedTaskMayDispatch) {
  auto thread = xpcom::CreateThread("drop-worker");
  ASSERT_TRUE(thread != nullptr);

  xpcom::Result from_destructor = xpcom::Result::Ok;
  EXPECT_EQ(xpcom::DispatchDelayed(thread, 3600000,
                                   [guard = DispatchOnDestroy(thread, &from_destructor)]() {}),
            xpcom::Result::Ok);

  EXPECT_EQ(thread->Shutdown(), xpcom::Result::Ok);
  EXPECT_EQ(from_destructor, xpcom::Result::ErrShutdown);
}

TEST_CASE(LastReferenceReleasedOnWorker) {
  std::promise<void> released;
  auto drained = std::make_shared<std::promise<void>>();
  auto drained_future = drained->get_future();
  {
    auto thread = xpcom::CreateThread("self-release-worker");
    ASSERT_TRUE(thread != nullptr);
    xpcom::IThread* raw = thread.Get();

    // The task owns the only remaining reference once `released` is set.
    EXPECT_EQ(xpcom::Dispatch(raw, [self = thread, gate = released.get_future().share()]() {
      gate.wait();
    }),
              xpcom::Result::Ok);
    // Work queued behind it must still run after the thread object is gone. It also arms
    // a flag set at thread exit, so that the detached worker cannot outlive this test.
    EXPECT_EQ(xpcom::Dispatch(raw, [drained]() {
      static thread_local SetOnThreadExit on_exit;
      on_exit.flag = &g_detached_worker_exited;
      drained->set_value();
    }), xpcom::Result::Ok);
  }
  released.set_value();
  EXPECT_TRUE(drained_future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  for (int i = 0; i < 2000 && !g_detached_worker_exited.load(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_TRUE(g_detached_worker_exited.load());
}

TEST_CASE(ExitedThreadIsNotMistakenForAnother) {
  auto worker = xpcom::CreateThread("exited-worker");
  ASSERT_TRUE(worker != nullptr);
  EXPECT_EQ(worker->Shutdown(), xpcom::Result::Ok);

  xpcom::ComPtr<xpcom::IEventLoop> loop;
  std::thread([&]() { loop = xpcom::CreateEventLoop(); }).join();
  ASSERT_TRUE(loop != nullptr);

  // The OS usually gives these threads the ID of one that has just exited.
  for (int i = 0; i < 20; ++i) {
    std::thread([&]() {
      EXPECT_FALSE(worker->IsOnCurrentThread());
      EXPECT_FALSE(loop->IsOnCurrentThread());
      bool ran = false;
      EXPECT_EQ(xpcom::DispatchSync(worker, [&]() { ran = true; }), xpcom::Result::ErrShutdown);
      EXPECT_FALSE(ran);
      EXPECT_EQ(worker->Shutdown(), xpcom::Result::Ok);
    }).join();
  }
}

TEST_CASE(ConcurrentShutdownWaitsForWorker) {
  auto thread = xpcom::CreateThread("busy-worker");
  ASSERT_TRUE(thread != nullptr);

  std::atomic<bool> task_done{false};
  EXPECT_EQ(xpcom::Dispatch(thread, [&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    task_done.store(true);
  }),
            xpcom::Result::Ok);

  std::atomic<int> returned_early{0};
  std::vector<std::thread> callers;
  for (int i = 0; i < 3; ++i) {
    callers.emplace_back([&]() {
      const xpcom::Result hr = thread->Shutdown();
      if (hr != xpcom::Result::Ok || !task_done.load() || thread->IsRunning()) {
        returned_early.fetch_add(1);
      }
    });
  }
  for (auto& caller : callers) {
    caller.join();
  }
  EXPECT_EQ(returned_early.load(), 0);
}

TEST_CASE(HugeDelaysDoNotFireEarly) {
  auto thread = xpcom::CreateThread("huge-delay-worker");
  ASSERT_TRUE(thread != nullptr);

  std::atomic<int> fired{0};
  for (const uint64_t delay_ms : {UINT64_MAX, UINT64_MAX / 2, UINT64_MAX / 1000000}) {
    EXPECT_EQ(xpcom::DispatchDelayed(thread, delay_ms, [&]() { fired.fetch_add(1); }),
              xpcom::Result::Ok);
  }

  // Shorter delays must still fire while the huge ones are pending.
  auto done = std::make_shared<std::promise<void>>();
  auto done_future = done->get_future();
  EXPECT_EQ(xpcom::DispatchDelayed(thread, 20, [done]() { done->set_value(); }),
            xpcom::Result::Ok);
  EXPECT_TRUE(done_future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  EXPECT_EQ(thread->Shutdown(), xpcom::Result::Ok);
  EXPECT_EQ(fired.load(), 0);
}

namespace {

std::atomic<int> g_function_calls{0};
void CountCall() { g_function_calls.fetch_add(1); }

struct CopyOnlyCallable {
  std::atomic<int>* calls;
  explicit CopyOnlyCallable(std::atomic<int>* c) : calls(c) {}
  CopyOnlyCallable(const CopyOnlyCallable&) = default;
  CopyOnlyCallable(CopyOnlyCallable&&) = delete;
  void operator()() { calls->fetch_add(100); }
};

}  // namespace

TEST_CASE(DispatchAcceptsNamedCallables) {
  auto thread = xpcom::CreateThread("named-callable-worker");
  ASSERT_TRUE(thread != nullptr);

  std::atomic<int> calls{0};
  auto named = [&calls]() { calls.fetch_add(1); };
  const auto const_named = named;
  EXPECT_EQ(xpcom::Dispatch(thread, named), xpcom::Result::Ok);
  EXPECT_EQ(xpcom::Dispatch(thread, named), xpcom::Result::Ok);  // Copied, so still usable.
  EXPECT_EQ(xpcom::Dispatch(thread, const_named), xpcom::Result::Ok);
  EXPECT_EQ(xpcom::Dispatch(thread, CountCall), xpcom::Result::Ok);
  EXPECT_EQ(xpcom::DispatchDelayed(thread, 0, named), xpcom::Result::Ok);

  const CopyOnlyCallable copy_only(&calls);
  EXPECT_EQ(xpcom::Dispatch(thread, copy_only), xpcom::Result::Ok);

  // Move-only callables must keep working.
  auto owned = std::make_unique<int>(10);
  auto move_only = [&calls, owned = std::move(owned)]() { calls.fetch_add(*owned); };
  EXPECT_EQ(xpcom::Dispatch(thread, std::move(move_only)), xpcom::Result::Ok);

  EXPECT_EQ(xpcom::DispatchSync(thread, named), xpcom::Result::Ok);
  EXPECT_EQ(calls.load(), 115);
  EXPECT_EQ(g_function_calls.load(), 1);
  EXPECT_EQ(thread->Shutdown(), xpcom::Result::Ok);
}

int main() { return xpcom_test::RunAll("test_thread"); }
