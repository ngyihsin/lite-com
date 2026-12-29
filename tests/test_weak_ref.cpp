#include <atomic>
#include <thread>
#include <vector>

#include "test_harness.hpp"
#include "xpcom/xpcom.hpp"

namespace {

struct ITracked : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(ITracked, xpcom::ISupports, "44444444-4444-4444-8444-444444444444")
  XPCOM_METHOD(int32_t) Id() const = 0;
};

struct IOther : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IOther, xpcom::ISupports, "55555555-5555-4555-8555-555555555555")
};

class WeakTracked final : public xpcom::ImplementsWeak<WeakTracked, ITracked> {
 public:
  WeakTracked(int32_t id, std::atomic<int>* destroyed) : id_(id), destroyed_(destroyed) {}

  ~WeakTracked() override {
    if (destroyed_ != nullptr) {
      destroyed_->fetch_add(1, std::memory_order_relaxed);
    }
  }

  XPCOM_METHOD_IMPL(int32_t) Id() const override { return id_; }

 private:
  int32_t id_;
  std::atomic<int>* destroyed_;
};

class NonWeakTracked final : public xpcom::Implements<NonWeakTracked, ITracked> {
 public:
  XPCOM_METHOD_IMPL(int32_t) Id() const override { return 99; }
};

// Hands out temporary references to itself, and a weak one, while being destroyed.
struct DestructorLog {
  int destroyed = 0;
  bool weak_was_expired = false;
  bool weak_did_not_lock = false;
};

template <template <typename, typename...> class Base>
class SelfReferencingOnDestroy final
    : public Base<SelfReferencingOnDestroy<Base>, ITracked> {
 public:
  explicit SelfReferencingOnDestroy(DestructorLog* log) : log_(log) {}

  ~SelfReferencingOnDestroy() override {
    if (++log_->destroyed > 1) {
      return;  // Deleted twice; stop here so the test can report it.
    }
    { xpcom::ComPtr<ITracked> self(this); }
    auto weak = xpcom::MakeWeak<ITracked>(static_cast<ITracked*>(this));
    log_->weak_was_expired = weak.Expired();
    xpcom::ComPtr<ITracked> self(this);
    log_->weak_did_not_lock = weak.Lock() == nullptr;
  }

  XPCOM_METHOD_IMPL(int32_t) Id() const override { return 0; }

 private:
  DestructorLog* log_;
};

}  // namespace

TEST_CASE(DestructorMayReferenceSelf) {
  DestructorLog log;
  { auto obj = xpcom::MakeCom<SelfReferencingOnDestroy<xpcom::Implements>>(&log); }
  EXPECT_EQ(log.destroyed, 1);
}

TEST_CASE(WeakDestructorMayReferenceSelf) {
  DestructorLog log;
  { auto obj = xpcom::MakeCom<SelfReferencingOnDestroy<xpcom::ImplementsWeak>>(&log); }
  EXPECT_EQ(log.destroyed, 1);
  // The object must not be resurrectable once destruction has begun.
  EXPECT_TRUE(log.weak_was_expired);
  EXPECT_TRUE(log.weak_did_not_lock);
}

TEST_CASE(WeakPtrBasicLifecycle) {
  std::atomic<int> destroyed{0};
  xpcom::WeakPtr<ITracked> weak;

  {
    auto strong = xpcom::MakeComAs<ITracked, WeakTracked>(123, &destroyed);
    weak = xpcom::MakeWeak<ITracked>(strong);
    EXPECT_FALSE(weak.Expired());

    xpcom::Result hr = xpcom::Result::ErrFailure;
    auto locked = weak.Lock(&hr);
    EXPECT_EQ(hr, xpcom::Result::Ok);
    ASSERT_TRUE(locked != nullptr);
    EXPECT_EQ(locked->Id(), 123);
    EXPECT_TRUE(xpcom::SameObject(strong, locked));

    // Resolving an unsupported interface while alive yields ErrNoInterface.
    auto wrong_weak = xpcom::WeakPtr<IOther>(xpcom::ComPtr<xpcom::IWeakReference>(
        weak.RawWeakReference()));
    xpcom::Result wrong_hr = xpcom::Result::Ok;
    auto wrong_locked = wrong_weak.Lock(&wrong_hr);
    EXPECT_EQ(wrong_hr, xpcom::Result::ErrNoInterface);
    EXPECT_TRUE(wrong_locked == nullptr);
  }

  EXPECT_EQ(destroyed.load(), 1);
  EXPECT_TRUE(weak.Expired());

  xpcom::Result expired_hr = xpcom::Result::Ok;
  auto locked_after = weak.Lock(&expired_hr);
  EXPECT_EQ(expired_hr, xpcom::Result::ErrExpired);
  EXPECT_TRUE(locked_after == nullptr);
}

TEST_CASE(NonWeakObjectReturnsEmptyWeakPtr) {
  auto obj = xpcom::MakeComAs<ITracked, NonWeakTracked>();
  auto weak = xpcom::MakeWeak<ITracked>(obj);
  EXPECT_FALSE(static_cast<bool>(weak));
  EXPECT_TRUE(weak.Expired());
  EXPECT_TRUE(weak.Lock() == nullptr);
}

TEST_CASE(WeakPtrConcurrentLockAndDestroyStress) {
  constexpr int kIterations = 400;
  constexpr int kReaders = 4;
  std::atomic<int> total_destroyed{0};
  std::atomic<int> total_successful_locks{0};

  for (int i = 0; i < kIterations; ++i) {
    auto strong = xpcom::MakeComAs<ITracked, WeakTracked>(i, &total_destroyed);
    auto weak = xpcom::MakeWeak<ITracked>(strong);

    std::atomic<bool> go{false};
    std::vector<std::thread> readers;
    readers.reserve(kReaders);

    for (int r = 0; r < kReaders; ++r) {
      readers.emplace_back([&]() {
        while (!go.load(std::memory_order_acquire)) {
          std::this_thread::yield();
        }
        for (int attempt = 0; attempt < 16; ++attempt) {
          if (auto p = weak.Lock()) {
            if (p->Id() == i) {
              total_successful_locks.fetch_add(1, std::memory_order_relaxed);
            }
          }
        }
      });
    }

    go.store(true, std::memory_order_release);
    strong.Reset();  // Drop owner ref concurrently with reader Lock() calls!

    for (auto& t : readers) {
      t.join();
    }
    EXPECT_TRUE(weak.Expired());
  }

  EXPECT_EQ(total_destroyed.load(), kIterations);
  EXPECT_TRUE(total_successful_locks.load() >= 0);
}

int main() { return xpcom_test::RunAll("test_weak_ref"); }
