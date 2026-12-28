#include <atomic>
#include <chrono>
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

int main() { return xpcom_test::RunAll("test_thread"); }
