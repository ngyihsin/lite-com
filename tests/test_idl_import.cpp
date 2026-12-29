// The generated header must compile on its own, so include nothing before it.
#include "test_import.hpp"

#include <string>

#include "test_harness.hpp"

namespace {

class ScheduledEcho final : public xpcom::Implements<ScheduledEcho, testidl::IScheduledEcho> {
 public:
  XPCOM_METHOD_IMPL(xpcom::Result) GetEchoCount(uint32_t* out_value) const override {
    *out_value = 0;
    return xpcom::Result::Ok;
  }
  XPCOM_METHOD_IMPL(xpcom::Result) GetTag(xpcom::StringView* out_value) const override {
    *out_value = DEFAULT_TAG;
    return xpcom::Result::Ok;
  }
  XPCOM_METHOD_IMPL(xpcom::Result) SetTag(xpcom::StringView) override {
    return xpcom::Result::ErrNotImplemented;
  }
  XPCOM_METHOD_IMPL(xpcom::Result) Echo(xpcom::StringView input, xpcom::IBuffer** out) override {
    return xpcom::CreateStringBuffer(input, out);
  }
  XPCOM_METHOD_IMPL(xpcom::Result) Bump(int32_t* value) override {
    ++*value;
    return xpcom::Result::Ok;
  }
  XPCOM_METHOD_IMPL(xpcom::Result) Schedule(xpcom::IEventTarget* target,
                                            xpcom::IRunnable* task) override {
    return target->Dispatch(task);
  }
  XPCOM_METHOD_IMPL(xpcom::Result) GetThread(xpcom::IThread**) override {
    return xpcom::Result::ErrNotImplemented;
  }
  XPCOM_METHOD_IMPL(xpcom::Result) GetLoop(xpcom::IEventLoop** loop) override {
    return xpcom::CreateEventLoop(loop);
  }
  XPCOM_METHOD_IMPL(xpcom::Result) CopyFrom(testidl::IEcho*) override {
    return xpcom::Result::Ok;
  }
};

}  // namespace

TEST_CASE(ImportedBaseInterfaceIsUsable) {
  auto echo = xpcom::MakeComAs<testidl::IScheduledEcho, ScheduledEcho>();

  // QueryInterface follows the base chain into the imported IDL file.
  auto base = echo.As<testidl::IEcho>();
  ASSERT_TRUE(base != nullptr);
  xpcom::StringView tag;
  EXPECT_EQ(base->GetTag(&tag), xpcom::Result::Ok);
  EXPECT_EQ(tag.ToStd(), "scheduled");

  xpcom::ComPtr<xpcom::IEventLoop> loop;
  EXPECT_EQ(echo->GetLoop(loop.Put()), xpcom::Result::Ok);
  ASSERT_TRUE(loop != nullptr);
  bool ran = false;
  EXPECT_EQ(echo->Schedule(loop.Get(), xpcom::MakeRunnable([&]() { ran = true; }).Get()),
            xpcom::Result::Ok);
  EXPECT_EQ(loop->ProcessNextEvent(false, nullptr), xpcom::Result::Ok);
  EXPECT_TRUE(ran);
}
