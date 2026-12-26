// ApplicationPayload.h first: see UtilsHeadersTest.cpp.
#include "hstream/src/libs/common/ApplicationPayload.h"

namespace hm::utils_headers {

bool ApplicationPayloadComesWithUtils() {
  // The payload's metadata type is one the batch library hands out for a name, the same at every call.
  const NvDsMetaType type = hm::UserApplicationPayload::ApplicationMetaType();
  return type >= NVDS_START_USER_META && type == hm::UserApplicationPayload::ApplicationMetaType() &&
      hm::HM_PAYLOAD_TYPE_FIELDMASK == hm::HM_PAYLOAD_TYPE_PLAY_TRACKER + 1;
}

} // namespace hm::utils_headers
