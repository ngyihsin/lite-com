#include <atomic>
#include <string>

#include "greeter.hpp"
#include "xpcom/xpcom.hpp"

namespace {

// A single COM component implementing BOTH demo::IGreeter and demo::ICalculator,
// plus lock-free thread-safe weak references via xpcom::ImplementsWeak.
class GreeterService final
    : public xpcom::ImplementsWeak<GreeterService, demo::IGreeter, demo::ICalculator> {
 public:
  XPCOM_METHOD_IMPL(xpcom::Result) GetCallCount(uint32_t* out_value) const override {
    XPCOM_ENSURE_ARG_POINTER(out_value);
    *out_value = call_count_.load(std::memory_order_relaxed);
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) GetPrefix(xpcom::StringView* out_value) const override {
    XPCOM_ENSURE_ARG_POINTER(out_value);
    *out_value = xpcom::StringView(prefix_);
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) SetPrefix(xpcom::StringView value) override {
    if (value.Empty()) {
      return xpcom::Result::ErrInvalidArg;
    }
    prefix_ = value.ToString();
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) Greet(xpcom::StringView name,
                                         xpcom::IBuffer** greeting) override {
    XPCOM_ENSURE_ARG_POINTER(greeting);
    *greeting = nullptr;
    if (name.Empty()) {
      return xpcom::Result::ErrInvalidArg;
    }
    call_count_.fetch_add(1, std::memory_order_relaxed);
    std::string message = prefix_ + ", " + name.ToString() + "!";
    return xpcom::CreateStringBuffer(message, greeting);
  }

  XPCOM_METHOD_IMPL(xpcom::Result) Add(int64_t a, int64_t b, int64_t* sum) override {
    XPCOM_ENSURE_ARG_POINTER(sum);
    *sum = a + b;
    return xpcom::Result::Ok;
  }

  XPCOM_METHOD_IMPL(xpcom::Result) Divide(double a, double b, double* quotient) override {
    XPCOM_ENSURE_ARG_POINTER(quotient);
    if (b == 0.0) {
      return xpcom::Result::ErrInvalidArg;
    }
    *quotient = a / b;
    return xpcom::Result::Ok;
  }

 private:
  std::string prefix_ = "Hello";
  std::atomic<uint32_t> call_count_{0};
};

}  // namespace

// Export the plugin module with a single C ABI descriptor block.
XPCOM_BEGIN_MODULE("demo.greeter")
  XPCOM_MODULE_CLASS("11111111-2222-4333-8444-555555555555",
                     GreeterService,
                     "@demo/greeter;1")
XPCOM_END_MODULE()
