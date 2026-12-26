// RenderSet.h first: see UtilsHeadersTest.cpp.
#include "hstream/src/libs/common/RenderSet.h"

namespace hm::utils_headers {

bool RenderSetComesWithUtils() {
  // Rendering opens a window, which a test has none of. Naming the function is enough to need its definition
  // at link time; the pointer is volatile so that the compiler keeps the name.
  bool (hm::RenderSet::* volatile render)(const std::string&, hm::surface::Surface, cudaStream_t) =
      &hm::RenderSet::render;
  return render != nullptr;
}

} // namespace hm::utils_headers
