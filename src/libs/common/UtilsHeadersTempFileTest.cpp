// TempFile.h first: see UtilsHeadersTest.cpp.
#include "hstream/src/libs/common/TempFile.h"

namespace hm::utils_headers {

bool TempFileComesWithUtils() {
  std::filesystem::path path;
  {
    hm::utils::TempFile file;
    path = file.getPath();
    if (path.empty() || !std::filesystem::is_regular_file(path))
      return false;
  }
  // The file goes with its owner.
  return !std::filesystem::exists(path);
}

} // namespace hm::utils_headers
