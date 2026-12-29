#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace xpcom {

// 128-bit ABI-stable UUID (compatible with COM GUID / XPCOM nsID layout).
struct Uuid {
  uint32_t m0 = 0;
  uint16_t m1 = 0;
  uint16_t m2 = 0;
  uint8_t m3[8] = {0, 0, 0, 0, 0, 0, 0, 0};

  constexpr bool operator==(const Uuid& rhs) const noexcept {
    return m0 == rhs.m0 && m1 == rhs.m1 && m2 == rhs.m2 &&
           m3[0] == rhs.m3[0] && m3[1] == rhs.m3[1] && m3[2] == rhs.m3[2] &&
           m3[3] == rhs.m3[3] && m3[4] == rhs.m3[4] && m3[5] == rhs.m3[5] &&
           m3[6] == rhs.m3[6] && m3[7] == rhs.m3[7];
  }

  constexpr bool operator!=(const Uuid& rhs) const noexcept {
    return !(*this == rhs);
  }

  constexpr bool IsNull() const noexcept {
    return *this == Uuid{};
  }

  // Compile-time parser for canonical UUID string: "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
  // Also accepts optional enclosing braces "{...}".
  static constexpr Uuid Parse(const char* str) noexcept {
    if (str == nullptr) {
      return Uuid{};
    }
    size_t offset = 0;
    if (str[0] == '{') {
      offset = 1;
    }

    auto hex_nibble = [](char c) constexpr -> uint32_t {
      if (c >= '0' && c <= '9') return static_cast<uint32_t>(c - '0');
      if (c >= 'a' && c <= 'f') return static_cast<uint32_t>(c - 'a' + 10);
      if (c >= 'A' && c <= 'F') return static_cast<uint32_t>(c - 'A' + 10);
      return 0xFFFFFFFFu;
    };

    auto parse_hex = [&](size_t pos, size_t count, bool& ok) constexpr -> uint32_t {
      uint32_t val = 0;
      for (size_t i = 0; i < count; ++i) {
        const uint32_t n = hex_nibble(str[pos + i]);
        if (n == 0xFFFFFFFFu) {
          ok = false;
          return 0;
        }
        val = (val << 4) | n;
      }
      return val;
    };

    // Reject short input first so nothing below reads past the terminator.
    for (size_t i = 0; i < 36; ++i) {
      if (str[offset + i] == '\0') {
        return Uuid{};
      }
    }

    // Check hyphen positions (8, 13, 18, 23 relative to offset)
    if (str[offset + 8] != '-' || str[offset + 13] != '-' ||
        str[offset + 18] != '-' || str[offset + 23] != '-') {
      return Uuid{};
    }

    bool ok = true;
    Uuid id{};
    id.m0 = parse_hex(offset + 0, 8, ok);
    id.m1 = static_cast<uint16_t>(parse_hex(offset + 9, 4, ok));
    id.m2 = static_cast<uint16_t>(parse_hex(offset + 14, 4, ok));
    id.m3[0] = static_cast<uint8_t>(parse_hex(offset + 19, 2, ok));
    id.m3[1] = static_cast<uint8_t>(parse_hex(offset + 21, 2, ok));
    id.m3[2] = static_cast<uint8_t>(parse_hex(offset + 24, 2, ok));
    id.m3[3] = static_cast<uint8_t>(parse_hex(offset + 26, 2, ok));
    id.m3[4] = static_cast<uint8_t>(parse_hex(offset + 28, 2, ok));
    id.m3[5] = static_cast<uint8_t>(parse_hex(offset + 30, 2, ok));
    id.m3[6] = static_cast<uint8_t>(parse_hex(offset + 32, 2, ok));
    id.m3[7] = static_cast<uint8_t>(parse_hex(offset + 34, 2, ok));

    const char end_char = str[offset + 36];
    if (offset == 1) {
      if (end_char != '}' || str[offset + 37] != '\0') {
        ok = false;
      }
    } else if (end_char != '\0') {
      ok = false;
    }

    return ok ? id : Uuid{};
  }

  // Writes canonical 36-char lowercase UUID + NUL terminator into `out[37]`.
  constexpr void Format(char (&out)[37]) const noexcept {
    constexpr char kHex[] = "0123456789abcdef";
    auto write_hex = [&](size_t pos, uint32_t value, size_t digits) constexpr {
      for (size_t i = 0; i < digits; ++i) {
        const size_t shift = (digits - 1 - i) * 4;
        out[pos + i] = kHex[(value >> shift) & 0xFu];
      }
    };

    write_hex(0, m0, 8);
    out[8] = '-';
    write_hex(9, m1, 4);
    out[13] = '-';
    write_hex(14, m2, 4);
    out[18] = '-';
    write_hex(19, m3[0], 2);
    write_hex(21, m3[1], 2);
    out[23] = '-';
    write_hex(24, m3[2], 2);
    write_hex(26, m3[3], 2);
    write_hex(28, m3[4], 2);
    write_hex(30, m3[5], 2);
    write_hex(32, m3[6], 2);
    write_hex(34, m3[7], 2);
    out[36] = '\0';
  }
};

static_assert(sizeof(Uuid) == 16, "Uuid must be exactly 16 bytes");
static_assert(std::is_standard_layout_v<Uuid>, "Uuid must be standard-layout");
static_assert(std::is_trivially_copyable_v<Uuid>, "Uuid must be trivially copyable");

// Semantic aliases matching XPCOM terminology.
using IID = Uuid;
using CID = Uuid;

// Hash functor for using Uuid as a key in std::unordered_map.
struct UuidHash {
  size_t operator()(const Uuid& id) const noexcept {
    uint64_t hi = (static_cast<uint64_t>(id.m0) << 32) |
                  (static_cast<uint64_t>(id.m1) << 16) |
                  static_cast<uint64_t>(id.m2);
    uint64_t lo = 0;
    for (int i = 0; i < 8; ++i) {
      lo = (lo << 8) | static_cast<uint64_t>(id.m3[i]);
    }
    // SplitMix64-inspired mixing
    uint64_t h = hi ^ (lo + 0x9e3779b97f4a7c15ULL + (hi << 6) + (hi >> 2));
    h ^= (h >> 30);
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= (h >> 27);
    h *= 0x94d049bb133111ebULL;
    h ^= (h >> 31);
    return static_cast<size_t>(h);
  }
};

// Trait mapping an interface type T to its compile-time IID.
template <typename Interface>
struct InterfaceTraits {
  static constexpr IID kId = Interface::kInterfaceId;
};

template <typename Interface>
constexpr const IID& InterfaceId() noexcept {
  return InterfaceTraits<Interface>::kId;
}

}  // namespace xpcom

namespace std {
template <>
struct hash<xpcom::Uuid> {
  size_t operator()(const xpcom::Uuid& id) const noexcept {
    return xpcom::UuidHash{}(id);
  }
};
}  // namespace std
