#include <string>

#include "test_harness.hpp"
#include "test_idl.hpp"
#include "xpcom/xpcom.hpp"

namespace {

// Uses the generated XPCOM_DECL_IECHO and XPCOM_DECL_IADVANCEDECHO macros!
class LocalEcho final : public xpcom::Implements<LocalEcho, testidl::IAdvancedEcho> {
 public:
  XPCOM_DECL_IECHO
  XPCOM_DECL_IADVANCEDECHO

 private:
  std::string tag_ = "local";
  uint32_t count_ = 0;
};

xpcom::Result LocalEcho::GetEchoCount(uint32_t* out_value) const {
  XPCOM_ENSURE_ARG_POINTER(out_value);
  *out_value = count_;
  return xpcom::Result::Ok;
}

xpcom::Result LocalEcho::GetTag(xpcom::StringView* out_value) const {
  XPCOM_ENSURE_ARG_POINTER(out_value);
  *out_value = xpcom::StringView(tag_);
  return xpcom::Result::Ok;
}

xpcom::Result LocalEcho::SetTag(xpcom::StringView value) {
  tag_ = value.ToString();
  return xpcom::Result::Ok;
}

xpcom::Result LocalEcho::Echo(xpcom::StringView input, xpcom::IBuffer** output) {
  XPCOM_ENSURE_ARG_POINTER(output);
  ++count_;
  return xpcom::CreateStringBuffer(tag_ + ":" + input.ToString(), output);
}

xpcom::Result LocalEcho::Bump(int32_t* value) {
  XPCOM_ENSURE_ARG_POINTER(value);
  *value += 1;
  return xpcom::Result::Ok;
}

xpcom::Result LocalEcho::EchoRepeated(xpcom::StringView input,
                                      uint32_t times,
                                      xpcom::IBuffer** output) {
  XPCOM_ENSURE_ARG_POINTER(output);
  ++count_;
  std::string s;
  for (uint32_t i = 0; i < times; ++i) {
    s += input.ToString();
  }
  return xpcom::CreateStringBuffer(s, output);
}

}  // namespace

TEST_CASE(IdlGeneratedConstantsAndInterfaces) {
  EXPECT_EQ(testidl::IEcho::MAGIC_VERSION, 42u);
  EXPECT_EQ(xpcom::InterfaceId<testidl::IEcho>(),
            xpcom::Uuid::Parse("10000000-2000-4000-8000-000000000001"));
  EXPECT_EQ(xpcom::InterfaceId<testidl::IAdvancedEcho>(),
            xpcom::Uuid::Parse("10000000-2000-4000-8000-000000000002"));

  auto adv = xpcom::MakeComAs<testidl::IAdvancedEcho, LocalEcho>();
  auto base = adv.As<testidl::IEcho>();
  ASSERT_TRUE(base != nullptr);

  xpcom::StringView tag;
  EXPECT_EQ(base->GetTag(&tag), xpcom::Result::Ok);
  EXPECT_EQ(tag.ToStd(), "local");
  EXPECT_EQ(base->SetTag("idl"), xpcom::Result::Ok);

  xpcom::ComPtr<xpcom::IBuffer> buf;
  EXPECT_EQ(base->Echo("hi", buf.Put()), xpcom::Result::Ok);
  ASSERT_TRUE(buf != nullptr);
  EXPECT_EQ(buf->AsStdStringView(), "idl:hi");

  int32_t num = 41;
  EXPECT_EQ(base->Bump(&num), xpcom::Result::Ok);
  EXPECT_EQ(num, 42);

  EXPECT_EQ(adv->EchoRepeated("ab", 3, buf.Put()), xpcom::Result::Ok);
  EXPECT_EQ(buf->AsStdStringView(), "ababab");

  uint32_t count = 0;
  EXPECT_EQ(base->GetEchoCount(&count), xpcom::Result::Ok);
  EXPECT_EQ(count, 2u);
}

int main() { return xpcom_test::RunAll("test_idl"); }
