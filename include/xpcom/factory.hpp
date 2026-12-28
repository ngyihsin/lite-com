#pragma once

#include <functional>
#include <new>
#include <utility>

#include "xpcom/com_ptr.hpp"
#include "xpcom/implements.hpp"
#include "xpcom/result.hpp"
#include "xpcom/slice.hpp"
#include "xpcom/supports.hpp"
#include "xpcom/uuid.hpp"

namespace xpcom {

// Factory interface for creating COM component instances by IID.
struct IFactory : public ISupports {
  XPCOM_DECLARE_INTERFACE(IFactory, ISupports, "00000001-0000-0000-c000-000000000046")

  XPCOM_METHOD(Result) CreateInstance(const IID& iid, void** out) = 0;
};

// Component registration interface (implemented by ComponentManager).
struct IComponentRegistrar : public ISupports {
  XPCOM_DECLARE_INTERFACE(IComponentRegistrar, ISupports,
                          "2417cbfe-65ad-48a6-b4b6-eb84db174392")

  XPCOM_METHOD(Result) RegisterFactory(const CID& cid,
                                       StringView class_name,
                                       StringView contract_id,
                                       IFactory* factory) = 0;

  XPCOM_METHOD(Result) UnregisterFactory(const CID& cid, IFactory* factory) = 0;

  XPCOM_METHOD(bool) IsCidRegistered(const CID& cid) const = 0;

  XPCOM_METHOD(bool) IsContractIdRegistered(StringView contract_id) const = 0;
};

// Component lookup, instantiation, service singleton management, and plugin loading.
struct IComponentManager : public ISupports {
  XPCOM_DECLARE_INTERFACE(IComponentManager, ISupports,
                          "d604ffc3-1ba3-4f6c-b65f-1ed4199364c3")

  XPCOM_METHOD(Result) CreateInstance(const CID& cid, const IID& iid, void** out) = 0;

  XPCOM_METHOD(Result) CreateInstanceByContractId(StringView contract_id,
                                                  const IID& iid,
                                                  void** out) = 0;

  XPCOM_METHOD(Result) GetService(const CID& cid, const IID& iid, void** out) = 0;

  XPCOM_METHOD(Result) GetServiceByContractId(StringView contract_id,
                                              const IID& iid,
                                              void** out) = 0;

  XPCOM_METHOD(Result) LoadModule(StringView library_path) = 0;

  XPCOM_METHOD(Result) Shutdown() = 0;
};

// Standard exception-safe factory creating default-constructible Impl objects.
template <typename Impl>
class GenericFactory final : public Implements<GenericFactory<Impl>, IFactory> {
 public:
  XPCOM_METHOD_IMPL(Result) CreateInstance(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;
    try {
      ComPtr<Impl> obj = MakeCom<Impl>();
      return obj->QueryInterface(iid, out);
    } catch (const std::bad_alloc&) {
      return Result::ErrOutOfMemory;
    } catch (...) {
      return Result::ErrFailure;
    }
  }
};

// Factory backed by an arbitrary C++ callable: Result(const IID&, void**)
class FunctionFactory final : public Implements<FunctionFactory, IFactory> {
 public:
  using CreateFunc = std::function<Result(const IID&, void**)>;

  explicit FunctionFactory(CreateFunc fn) : fn_(std::move(fn)) {}

  XPCOM_METHOD_IMPL(Result) CreateInstance(const IID& iid, void** out) override {
    XPCOM_ENSURE_ARG_POINTER(out);
    *out = nullptr;
    if (!fn_) {
      return Result::ErrNotInitialized;
    }
    try {
      return fn_(iid, out);
    } catch (const std::bad_alloc&) {
      return Result::ErrOutOfMemory;
    } catch (...) {
      return Result::ErrFailure;
    }
  }

 private:
  CreateFunc fn_;
};

// C++ helper to instantiate a GenericFactory<Impl>.
template <typename Impl>
ComPtr<IFactory> MakeFactory() {
  return MakeComAs<IFactory, GenericFactory<Impl>>();
}

// C++ helper to instantiate a FunctionFactory from any callable.
inline ComPtr<IFactory> MakeFactory(FunctionFactory::CreateFunc fn) {
  return MakeComAs<IFactory, FunctionFactory>(std::move(fn));
}

}  // namespace xpcom
