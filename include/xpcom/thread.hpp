#pragma once

#include <cstdint>
#include <future>
#include <type_traits>
#include <utility>

#include "xpcom/abi.hpp"
#include "xpcom/com_ptr.hpp"
#include "xpcom/implements.hpp"
#include "xpcom/result.hpp"
#include "xpcom/slice.hpp"
#include "xpcom/supports.hpp"

namespace xpcom {

// Unit of executable work passed across event targets / threads.
struct IRunnable : public ISupports {
  XPCOM_DECLARE_INTERFACE(IRunnable, ISupports, "4a2abaf0-6886-11d3-9382-00104ba0fd40")

  XPCOM_METHOD(Result) Run() = 0;
};

// Target capable of accepting asynchronous and delayed tasks.
struct IEventTarget : public ISupports {
  XPCOM_DECLARE_INTERFACE(IEventTarget, ISupports, "a0605c0b-17f5-4681-b8cd-a1cd75d42559")

  XPCOM_METHOD(Result) Dispatch(IRunnable* task) = 0;
  // Delays longer than 100 years are treated as 100 years.
  XPCOM_METHOD(Result) DispatchDelayed(IRunnable* task, uint64_t delay_ms) = 0;
  XPCOM_METHOD(bool) IsOnCurrentThread() const = 0;
};

// Dedicated background worker thread backed by a FIFO + timer event queue.
// Releasing the last reference shuts the thread down and joins it. If that happens on the
// worker itself, already-queued immediate tasks still run and the thread then exits unjoined.
struct IThread : public IEventTarget {
  XPCOM_DECLARE_INTERFACE(IThread, IEventTarget, "5801d1cb-4018-4b6d-820b-3a2c4b41e7f2")

  // Drains already-queued immediate tasks, stops the worker loop, and joins the thread.
  // Concurrent callers all block until the worker has exited.
  XPCOM_METHOD(Result) Shutdown() = 0;
  XPCOM_METHOD(bool) IsRunning() const = 0;
};

// Manually pumpable event loop bound to the thread that created it (e.g. main/UI thread).
struct IEventLoop : public IEventTarget {
  XPCOM_DECLARE_INTERFACE(IEventLoop, IEventTarget, "9c8b4e10-3a45-4c92-8e1a-2f4b8c6d1a33")

  // Processes at most one ready event. If `may_wait` is true, blocks until an event arrives
  // or Quit() is called. Sets `*processed` (if non-null) to true if an event ran.
  XPCOM_METHOD(Result) ProcessNextEvent(bool may_wait, bool* processed) = 0;

  // Runs the loop until Quit() is called and pending immediate tasks are drained.
  XPCOM_METHOD(Result) RunLoop() = 0;

  // Signals the event loop to stop accepting new events and exit RunLoop().
  XPCOM_METHOD(Result) Quit() = 0;
};

// Factory functions (ABI-safe).
XPCOM_API Result CreateThread(StringView name, IThread** out) noexcept;
XPCOM_API Result CreateEventLoop(IEventLoop** out) noexcept;

// ---------------------------------------------------------------------------
// Modern C++ convenience wrappers
// ---------------------------------------------------------------------------

inline ComPtr<IThread> CreateThread(StringView name = {}) noexcept {
  ComPtr<IThread> thread;
  (void)CreateThread(name, thread.Put());
  return thread;
}

inline ComPtr<IEventLoop> CreateEventLoop() noexcept {
  ComPtr<IEventLoop> loop;
  (void)CreateEventLoop(loop.Put());
  return loop;
}

namespace detail {

template <typename Callable>
class LambdaRunnable final : public Implements<LambdaRunnable<Callable>, IRunnable> {
 public:
  template <typename F>
  explicit LambdaRunnable(F&& fn) : fn_(std::forward<F>(fn)) {}

  XPCOM_METHOD_IMPL(Result) Run() override {
    try {
      if constexpr (std::is_same_v<std::invoke_result_t<Callable&>, Result>) {
        return fn_();
      } else {
        fn_();
        return Result::Ok;
      }
    } catch (...) {
      return Result::ErrFailure;
    }
  }

 private:
  Callable fn_;
};

}  // namespace detail

// Wraps any callable (`void()` or `Result()`) in an IRunnable COM object.
template <typename Callable>
ComPtr<IRunnable> MakeRunnable(Callable&& fn) {
  using Decayed = std::decay_t<Callable>;
  return MakeComAs<IRunnable, detail::LambdaRunnable<Decayed>>(std::forward<Callable>(fn));
}

// Dispatches a lambda/callable asynchronously to `target`.
template <typename Callable>
Result Dispatch(IEventTarget* target, Callable&& fn) {
  XPCOM_ENSURE_ARG_POINTER(target);
  ComPtr<IRunnable> runnable = MakeRunnable(std::forward<Callable>(fn));
  return target->Dispatch(runnable.Get());
}

template <typename Target, typename Callable>
Result Dispatch(const ComPtr<Target>& target, Callable&& fn) {
  return Dispatch(static_cast<IEventTarget*>(target.Get()), std::forward<Callable>(fn));
}

// Dispatches a lambda/callable after `delay_ms` milliseconds.
template <typename Callable>
Result DispatchDelayed(IEventTarget* target, uint64_t delay_ms, Callable&& fn) {
  XPCOM_ENSURE_ARG_POINTER(target);
  ComPtr<IRunnable> runnable = MakeRunnable(std::forward<Callable>(fn));
  return target->DispatchDelayed(runnable.Get(), delay_ms);
}

template <typename Target, typename Callable>
Result DispatchDelayed(const ComPtr<Target>& target, uint64_t delay_ms, Callable&& fn) {
  return DispatchDelayed(
      static_cast<IEventTarget*>(target.Get()), delay_ms, std::forward<Callable>(fn));
}

// Dispatches a callable to `target` and blocks until it finishes.
// If already executing on `target`, invokes inline to prevent self-deadlock.
template <typename Callable>
Result DispatchSync(IEventTarget* target, Callable&& fn) {
  XPCOM_ENSURE_ARG_POINTER(target);
  if (target->IsOnCurrentThread()) {
    try {
      if constexpr (std::is_same_v<std::invoke_result_t<Callable&>, Result>) {
        return fn();
      } else {
        fn();
        return Result::Ok;
      }
    } catch (...) {
      return Result::ErrFailure;
    }
  }

  std::promise<Result> done;
  std::future<Result> fut = done.get_future();

  auto task = MakeRunnable([&fn, &done]() mutable {
    Result r = Result::Ok;
    try {
      if constexpr (std::is_same_v<std::invoke_result_t<Callable&>, Result>) {
        r = fn();
      } else {
        fn();
      }
    } catch (...) {
      r = Result::ErrFailure;
    }
    done.set_value(r);
  });

  const Result dispatch_res = target->Dispatch(task.Get());
  if (Failed(dispatch_res)) {
    return dispatch_res;
  }
  return fut.get();
}

template <typename Target, typename Callable>
Result DispatchSync(const ComPtr<Target>& target, Callable&& fn) {
  return DispatchSync(static_cast<IEventTarget*>(target.Get()), std::forward<Callable>(fn));
}

}  // namespace xpcom
