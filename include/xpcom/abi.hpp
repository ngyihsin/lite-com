#pragma once

#include <cstddef>
#include <cstdint>

// ABI version bumped on any breaking change to interface vtables or C ABI structs.
#define XPCOM_ABI_VERSION 1u

// Calling convention for cross-module COM interface methods.
#if defined(_WIN32)
#define XPCOM_CALL __stdcall
#else
#define XPCOM_CALL
#endif

// Standard interface method declaration helper.
#define XPCOM_METHOD(ReturnType) virtual ReturnType XPCOM_CALL
#define XPCOM_METHOD_IMPL(ReturnType) ReturnType XPCOM_CALL

// Symbol visibility for shared library / plugin exports.
#if defined(_WIN32)
#define XPCOM_SYMBOL_EXPORT __declspec(dllexport)
#define XPCOM_SYMBOL_IMPORT __declspec(dllimport)
#else
#define XPCOM_SYMBOL_EXPORT __attribute__((visibility("default")))
#define XPCOM_SYMBOL_IMPORT __attribute__((visibility("default")))
#endif

#if defined(XPCOM_SHARED_BUILD)
#if defined(XPCOM_BUILDING_LIB)
#define XPCOM_API XPCOM_SYMBOL_EXPORT
#else
#define XPCOM_API XPCOM_SYMBOL_IMPORT
#endif
#else
#define XPCOM_API
#endif

// C ABI export for dynamic plugin module entry points.
#define XPCOM_PLUGIN_EXPORT extern "C" XPCOM_SYMBOL_EXPORT

namespace xpcom {

inline constexpr uint32_t kAbiVersion = XPCOM_ABI_VERSION;

}  // namespace xpcom
