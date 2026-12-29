#include <atomic>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "test_harness.hpp"
#include "xpcom/xpcom.hpp"

namespace {

struct IAlpha : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IAlpha, xpcom::ISupports, "11111111-1111-4111-8111-111111111111")
  XPCOM_METHOD(int32_t) AlphaValue() const = 0;
};

struct IAlphaEx : public IAlpha {
  XPCOM_DECLARE_INTERFACE(IAlphaEx, IAlpha, "11111111-1111-4111-8111-222222222222")
  XPCOM_METHOD(int32_t) AlphaExValue() const = 0;
};

struct IBeta : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IBeta, xpcom::ISupports, "22222222-2222-4222-8222-222222222222")
  XPCOM_METHOD(int32_t) BetaValue() const = 0;
};

struct IGamma : public xpcom::ISupports {
  XPCOM_DECLARE_INTERFACE(IGamma, xpcom::ISupports, "33333333-3333-4333-8333-333333333333")
  XPCOM_METHOD(int32_t) GammaValue() const = 0;
};

class DualObject final : public xpcom::Implements<DualObject, IAlphaEx, IBeta> {
 public:
  explicit DualObject(std::atomic<int>* destroyed_counter)
      : destroyed_(destroyed_counter) {}

  ~DualObject() override {
    if (destroyed_ != nullptr) {
      destroyed_->fetch_add(1, std::memory_order_relaxed);
    }
  }

  XPCOM_METHOD_IMPL(int32_t) AlphaValue() const override { return 10; }
  XPCOM_METHOD_IMPL(int32_t) AlphaExValue() const override { return 11; }
  XPCOM_METHOD_IMPL(int32_t) BetaValue() const override { return 20; }

 private:
  std::atomic<int>* destroyed_;
};

}  // namespace

TEST_CASE(UuidParseFormatAndHash) {
  constexpr auto id = xpcom::Uuid::Parse("A1B2C3D4-e5f6-4a7b-8c9d-0e1f2a3b4c5d");
  constexpr auto braced = xpcom::Uuid::Parse("{a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d}");
  constexpr auto invalid = xpcom::Uuid::Parse("not-a-valid-uuid");

  EXPECT_FALSE(id.IsNull());
  EXPECT_EQ(id, braced);
  EXPECT_TRUE(invalid.IsNull());

  char formatted[37] = {};
  id.Format(formatted);
  EXPECT_EQ(std::string(formatted), "a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d");

  std::unordered_map<xpcom::Uuid, int> map;
  map[id] = 77;
  EXPECT_EQ(map[braced], 77);
}

TEST_CASE(ResultAndTryMacro) {
  EXPECT_TRUE(xpcom::Succeeded(xpcom::Result::Ok));
  EXPECT_TRUE(xpcom::Succeeded(xpcom::Result::False));
  EXPECT_TRUE(xpcom::Failed(xpcom::Result::ErrNoInterface));
  EXPECT_TRUE(xpcom::Failed(xpcom::Result::ErrInvalidArg));
  EXPECT_EQ(std::string(xpcom::ResultToString(xpcom::Result::Ok)), "Ok");
  EXPECT_EQ(std::string(xpcom::ResultToString(xpcom::Result::ErrExpired)), "ErrExpired");

  auto fn = [](bool fail) -> xpcom::Result {
    XPCOM_TRY(fail ? xpcom::Result::ErrInvalidArg : xpcom::Result::Ok);
    return xpcom::Result::Ok;
  };
  EXPECT_EQ(fn(false), xpcom::Result::Ok);
  EXPECT_EQ(fn(true), xpcom::Result::ErrInvalidArg);
}

TEST_CASE(BufferAndSlices) {
  auto str_buf = xpcom::MakeStringBuffer("hello xpcom");
  ASSERT_TRUE(str_buf != nullptr);
  EXPECT_EQ(str_buf->Size(), 11u);
  EXPECT_EQ(str_buf->AsStdStringView(), "hello xpcom");
  EXPECT_EQ(std::strcmp(reinterpret_cast<const char*>(str_buf->Data()), "hello xpcom"), 0);

  const uint8_t raw[] = {1, 2, 3, 4};
  auto byte_buf = xpcom::MakeBuffer(xpcom::ByteSlice(raw, sizeof(raw)));
  ASSERT_TRUE(byte_buf != nullptr);
  EXPECT_EQ(byte_buf->Size(), 4u);
  EXPECT_EQ(byte_buf->Data()[0], 1);
  EXPECT_EQ(byte_buf->Data()[3], 4);

  xpcom::ComPtr<xpcom::IBuffer> empty_buf;
  EXPECT_EQ(xpcom::CreateStringBuffer(xpcom::StringView(), empty_buf.Put()), xpcom::Result::Ok);
  ASSERT_TRUE(empty_buf != nullptr);
  EXPECT_EQ(empty_buf->Size(), 0u);
}

TEST_CASE(MultiInterfaceQueryInterfaceAndIdentity) {
  std::atomic<int> destroyed{0};
  {
    auto obj = xpcom::MakeCom<DualObject>(&destroyed);
    EXPECT_EQ(destroyed.load(), 0);

    // Direct interface and ancestor interface (IAlpha via IAlphaEx base chain)
    xpcom::ComPtr<IAlphaEx> alpha_ex = obj.As<IAlphaEx>();
    ASSERT_TRUE(alpha_ex != nullptr);
    EXPECT_EQ(alpha_ex->AlphaExValue(), 11);

    xpcom::ComPtr<IAlpha> alpha = alpha_ex.As<IAlpha>();
    ASSERT_TRUE(alpha != nullptr);
    EXPECT_EQ(alpha->AlphaValue(), 10);

    // Sibling interface via QueryInterface
    xpcom::ComPtr<IBeta> beta = alpha.As<IBeta>();
    ASSERT_TRUE(beta != nullptr);
    EXPECT_EQ(beta->BetaValue(), 20);

    // Query back from IBeta -> IAlphaEx
    xpcom::ComPtr<IAlphaEx> roundtrip = xpcom::QueryInterface<IAlphaEx>(beta);
    ASSERT_TRUE(roundtrip != nullptr);
    EXPECT_EQ(roundtrip.Get(), alpha_ex.Get());

    // Canonical ISupports identity rule across distinct vtables
    EXPECT_TRUE(xpcom::SameObject(alpha, beta));
    EXPECT_TRUE(xpcom::SameObject(alpha_ex, beta));

    // Unsupported interface returns ErrNoInterface and leaves pointer null
    xpcom::Result hr = xpcom::Result::Ok;
    xpcom::ComPtr<IGamma> gamma = xpcom::QueryInterface<IGamma>(beta, &hr);
    EXPECT_EQ(hr, xpcom::Result::ErrNoInterface);
    EXPECT_TRUE(gamma == nullptr);
  }
  // All references released -> destructor must have run exactly once.
  EXPECT_EQ(destroyed.load(), 1);
}

TEST_CASE(ComPtrMoveAdoptDetach) {
  std::atomic<int> destroyed{0};
  IAlpha* raw = nullptr;
  {
    auto alpha = xpcom::MakeComAs<IAlpha, DualObject>(&destroyed);
    raw = alpha.Detach();
    EXPECT_TRUE(alpha == nullptr);
  }
  EXPECT_EQ(destroyed.load(), 0);

  {
    auto adopted = xpcom::ComPtr<IAlpha>::Adopt(raw);
    auto moved = std::move(adopted);
    EXPECT_TRUE(adopted == nullptr);
    ASSERT_TRUE(moved != nullptr);
    EXPECT_EQ(moved->AlphaValue(), 10);
  }
  EXPECT_EQ(destroyed.load(), 1);
}

// Constant evaluation rejects out-of-bounds reads, so these fail to compile if Parse overruns.
static_assert(xpcom::Uuid::Parse("").IsNull());
static_assert(xpcom::Uuid::Parse("{").IsNull());
static_assert(xpcom::Uuid::Parse("abc").IsNull());
static_assert(xpcom::Uuid::Parse("12345678-1234-1234-1234").IsNull());
static_assert(xpcom::Uuid::Parse("{12345678-1234-1234-1234-123456789abc").IsNull());
static_assert(!xpcom::Uuid::Parse("{12345678-1234-1234-1234-123456789abc}").IsNull());

TEST_CASE(UuidParseRejectsEveryTruncation) {
  const std::string full = "12345678-1234-1234-1234-123456789abc";
  EXPECT_FALSE(xpcom::Uuid::Parse(full.c_str()).IsNull());
  for (size_t n = 0; n < full.size(); ++n) {
    // Exactly sized heap buffer, so AddressSanitizer catches any overrun.
    const std::vector<char> text = [&]() {
      std::vector<char> v(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(n));
      v.push_back('\0');
      v.shrink_to_fit();
      return v;
    }();
    EXPECT_TRUE(xpcom::Uuid::Parse(text.data()).IsNull());
  }
}

int main() { return xpcom_test::RunAll("test_core"); }
