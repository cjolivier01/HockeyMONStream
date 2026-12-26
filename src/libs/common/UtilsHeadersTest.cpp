// pipeline_utils.h comes first here. Each of the other four headers of :utils comes first in a source of its
// own beside this one, and the test depends on :utils alone: what a header needs has to come with it, and what
// it declares has to link, on either backend.
#include "hstream/src/libs/common/pipeline_utils.h"

#include <cstring>
#include <iostream>

namespace hm::utils_headers {
bool ApplicationPayloadComesWithUtils();
bool PlotContextComesWithUtils();
bool RenderSetComesWithUtils();
bool TempFileComesWithUtils();
} // namespace hm::utils_headers

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

} // namespace

int main() {
  bool ok = true;
  ok &= expect(
      std::strcmp(hm::gstStateToString(GST_STATE_READY), "READY") == 0,
      "pipeline_utils.h must come with :utils, with the functions it declares");
  ok &= expect(
      hm::utils_headers::ApplicationPayloadComesWithUtils(),
      "ApplicationPayload.h must come with :utils, with the functions it declares");
  ok &= expect(
      hm::utils_headers::PlotContextComesWithUtils(),
      "PlotContext.h must come with :utils, with the functions it declares");
  ok &= expect(
      hm::utils_headers::RenderSetComesWithUtils(), "RenderSet.h must come with :utils, with the function it declares");
  ok &= expect(hm::utils_headers::TempFileComesWithUtils(), "TempFile.h must come with :utils and make its file");
  if (!ok)
    return 1;
  std::cout << "UtilsHeadersTest passed\n";
  return 0;
}
