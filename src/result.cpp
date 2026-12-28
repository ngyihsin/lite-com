#include "xpcom/result.hpp"

namespace xpcom {

const char* ResultToString(Result r) noexcept {
  switch (r) {
    case Result::Ok:
      return "Ok";
    case Result::False:
      return "False";
    case Result::ErrFailure:
      return "ErrFailure";
    case Result::ErrNotImplemented:
      return "ErrNotImplemented";
    case Result::ErrNoInterface:
      return "ErrNoInterface";
    case Result::ErrInvalidPointer:
      return "ErrInvalidPointer";
    case Result::ErrAborted:
      return "ErrAborted";
    case Result::ErrUnexpected:
      return "ErrUnexpected";
    case Result::ErrOutOfMemory:
      return "ErrOutOfMemory";
    case Result::ErrInvalidArg:
      return "ErrInvalidArg";
    case Result::ErrNotInitialized:
      return "ErrNotInitialized";
    case Result::ErrAlreadyInitialized:
      return "ErrAlreadyInitialized";
    case Result::ErrNotFound:
      return "ErrNotFound";
    case Result::ErrAlreadyExists:
      return "ErrAlreadyExists";
    case Result::ErrFactoryNotRegistered:
      return "ErrFactoryNotRegistered";
    case Result::ErrModuleLoadFailed:
      return "ErrModuleLoadFailed";
    case Result::ErrAbiMismatch:
      return "ErrAbiMismatch";
    case Result::ErrExpired:
      return "ErrExpired";
    case Result::ErrShutdown:
      return "ErrShutdown";
    case Result::ErrWouldBlock:
      return "ErrWouldBlock";
    case Result::ErrOutOfRange:
      return "ErrOutOfRange";
  }
  return Succeeded(r) ? "Ok(Custom)" : "Err(Custom)";
}

}  // namespace xpcom
