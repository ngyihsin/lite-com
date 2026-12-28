#include "xpcom/thread.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace xpcom {

namespace {

using Clock = std::chrono::steady_clock;

class TaskQueue {
 public:
  Result Push(IRunnable* task) {
    XPCOM_ENSURE_ARG_POINTER(task);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_) {
        return Result::ErrShutdown;
      }
      immediate_.emplace_back(task);
    }
    cv_.notify_one();
    return Result::Ok;
  }

  Result PushDelayed(IRunnable* task, uint64_t delay_ms) {
    XPCOM_ENSURE_ARG_POINTER(task);
    if (delay_ms == 0) {
      return Push(task);
    }
    const Clock::time_point due = Clock::now() + std::chrono::milliseconds(delay_ms);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_) {
        return Result::ErrShutdown;
      }
      delayed_.push(DelayedEntry{due, next_seq_++, ComPtr<IRunnable>(task)});
    }
    cv_.notify_one();
    return Result::Ok;
  }

  // Pops the next ready task. Returns true if a task was popped, false if stopped/drained
  // (or empty when may_wait == false).
  bool PopNext(bool may_wait, ComPtr<IRunnable>& out) {
    // Declared before the lock so dropped tasks are destroyed after it is released: their
    // destructors may run arbitrary code, including dispatching to this queue.
    DelayedQueue dropped;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      PromoteDueDelayedLocked();
      if (!immediate_.empty()) {
        out = std::move(immediate_.front());
        immediate_.pop_front();
        return true;
      }
      if (stopped_) {
        // Drop any non-due future delayed tasks on shutdown so we never hang.
        dropped.swap(delayed_);
        return false;
      }
      if (!may_wait) {
        return false;
      }
      if (!delayed_.empty()) {
        const Clock::time_point next_due = delayed_.top().due;
        cv_.wait_until(lock, next_due);
      } else {
        cv_.wait(lock);
      }
    }
  }

  void Stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
    }
    cv_.notify_all();
  }

  bool IsStopped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopped_;
  }

 private:
  struct DelayedEntry {
    Clock::time_point due;
    uint64_t seq;
    ComPtr<IRunnable> task;

    bool operator>(const DelayedEntry& other) const noexcept {
      if (due != other.due) {
        return due > other.due;
      }
      return seq > other.seq;
    }
  };

  using DelayedQueue =
      std::priority_queue<DelayedEntry, std::vector<DelayedEntry>, std::greater<DelayedEntry>>;

  void PromoteDueDelayedLocked() {
    if (delayed_.empty()) {
      return;
    }
    const Clock::time_point now = Clock::now();
    while (!delayed_.empty() && delayed_.top().due <= now) {
      // const_cast is safe because we immediately pop the element.
      immediate_.push_back(std::move(const_cast<DelayedEntry&>(delayed_.top()).task));
      delayed_.pop();
    }
  }

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<ComPtr<IRunnable>> immediate_;
  DelayedQueue delayed_;
  uint64_t next_seq_ = 0;
  bool stopped_ = false;
};

class WorkerThreadImpl final : public Implements<WorkerThreadImpl, IThread> {
 public:
  explicit WorkerThreadImpl(std::string name)
      : name_(std::move(name)), state_(std::make_shared<State>()) {
    worker_ = std::thread([state = state_]() { ThreadMain(*state); });
    state_->worker_id = worker_.get_id();
    state_->id_ready.store(true, std::memory_order_release);
  }

  ~WorkerThreadImpl() override {
    if (IsOnCurrentThread() && worker_.joinable()) {
      // The last reference was dropped by a task on the worker itself, which cannot join
      // itself. Let it drain the queue and exit on its own; it keeps `state_` alive.
      state_->queue.Stop();
      worker_.detach();
      return;
    }
    (void)Shutdown();
  }

  XPCOM_METHOD_IMPL(Result) Dispatch(IRunnable* task) override {
    return state_->queue.Push(task);
  }

  XPCOM_METHOD_IMPL(Result) DispatchDelayed(IRunnable* task, uint64_t delay_ms) override {
    return state_->queue.PushDelayed(task, delay_ms);
  }

  XPCOM_METHOD_IMPL(bool) IsOnCurrentThread() const override {
    return std::this_thread::get_id() == state_->worker_id;
  }

  XPCOM_METHOD_IMPL(Result) Shutdown() override {
    if (IsOnCurrentThread()) {
      return Result::ErrInvalidArg;
    }
    std::thread to_join;
    {
      std::lock_guard<std::mutex> lock(join_mutex_);
      state_->queue.Stop();
      if (worker_.joinable()) {
        to_join = std::move(worker_);
      }
    }
    if (to_join.joinable()) {
      to_join.join();
    }
    state_->running.store(false, std::memory_order_release);
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(bool) IsRunning() const override {
    return state_->running.load(std::memory_order_acquire);
  }

 private:
  // Shared with the worker so it can outlive the COM object (see the destructor).
  struct State {
    TaskQueue queue;
    std::thread::id worker_id;
    std::atomic<bool> running{true};
    std::atomic<bool> id_ready{false};
  };

  static void ThreadMain(State& state) {
    while (!state.id_ready.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    ComPtr<IRunnable> task;
    while (state.queue.PopNext(true, task)) {
      if (task) {
        (void)task->Run();
        task.Reset();
      }
    }
    state.running.store(false, std::memory_order_release);
  }

  std::string name_;
  std::shared_ptr<State> state_;
  std::mutex join_mutex_;
  std::thread worker_;
};

class EventLoopImpl final : public Implements<EventLoopImpl, IEventLoop> {
 public:
  EventLoopImpl() : owner_thread_id_(std::this_thread::get_id()) {}

  XPCOM_METHOD_IMPL(Result) Dispatch(IRunnable* task) override {
    return queue_.Push(task);
  }

  XPCOM_METHOD_IMPL(Result) DispatchDelayed(IRunnable* task, uint64_t delay_ms) override {
    return queue_.PushDelayed(task, delay_ms);
  }

  XPCOM_METHOD_IMPL(bool) IsOnCurrentThread() const override {
    return std::this_thread::get_id() == owner_thread_id_;
  }

  XPCOM_METHOD_IMPL(Result) ProcessNextEvent(bool may_wait, bool* processed) override {
    if (processed != nullptr) {
      *processed = false;
    }
    ComPtr<IRunnable> task;
    if (!queue_.PopNext(may_wait, task)) {
      return queue_.IsStopped() ? Result::ErrShutdown : Result::Ok;
    }
    if (task) {
      (void)task->Run();
    }
    if (processed != nullptr) {
      *processed = true;
    }
    return Result::Ok;
  }

  XPCOM_METHOD_IMPL(Result) RunLoop() override {
    for (;;) {
      bool processed = false;
      const Result hr = ProcessNextEvent(true, &processed);
      if (!processed && hr == Result::ErrShutdown) {
        return Result::Ok;
      }
    }
  }

  XPCOM_METHOD_IMPL(Result) Quit() override {
    queue_.Stop();
    return Result::Ok;
  }

 private:
  std::thread::id owner_thread_id_;
  TaskQueue queue_;
};

}  // namespace

Result CreateThread(StringView name, IThread** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  try {
    ComPtr<IThread> t = MakeComAs<IThread, WorkerThreadImpl>(name.ToString());
    *out = t.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

Result CreateEventLoop(IEventLoop** out) noexcept {
  XPCOM_ENSURE_ARG_POINTER(out);
  *out = nullptr;
  try {
    ComPtr<IEventLoop> loop = MakeComAs<IEventLoop, EventLoopImpl>();
    *out = loop.Detach();
    return Result::Ok;
  } catch (const std::bad_alloc&) {
    return Result::ErrOutOfMemory;
  } catch (...) {
    return Result::ErrFailure;
  }
}

}  // namespace xpcom
