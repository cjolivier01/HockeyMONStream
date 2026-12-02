#pragma once

#include <cstring>
#include <type_traits>

namespace hm::dsbase {
// SDK descriptors cross a C ABI. Inspect incoming enum fields by their raw
// integer representation so an unsupported code can be rejected safely.
template <class Enum>
std::underlying_type_t<Enum> SdkEnumCode(const Enum& field) {
  std::underlying_type_t<Enum> value;
  std::memcpy(&value, &field, sizeof(value));
  return value;
}
} // namespace hm::dsbase
