#include "hstream/src/libs/common/ApplicationPayload.h"

#include <memory>
#include <string>

namespace {
struct Lifetime {
  unsigned copies = 0;
  unsigned destroyed = 0;
};

struct Payload : hm::UserApplicationPayload {
  Payload(Lifetime& lifetime, std::string value) : lifetime(lifetime), value(std::move(value)) {}
  ~Payload() override {
    ++lifetime.destroyed;
  }
  static hm::HmPayloadType PayloadSubType() {
    return hm::HM_PAYLOAD_TYPE_FIELDMASK;
  }
  Payload* CreateCopy() const override {
    ++lifetime.copies;
    return new Payload(lifetime, value);
  }

  Lifetime& lifetime;
  std::string value;
};

struct OtherPayload : hm::UserApplicationPayload {
  static hm::HmPayloadType PayloadSubType() {
    return hm::HM_PAYLOAD_TYPE_PLAY_TRACKER;
  }
};

using Batch = std::unique_ptr<NvDsBatchMeta, decltype(&nvds_destroy_batch_meta)>;

void TestCopyAndRelease(bool release_source_first) {
  Lifetime lifetime;
  Batch first(nvds_create_batch_meta(1), nvds_destroy_batch_meta);
  Batch second(nvds_create_batch_meta(1), nvds_destroy_batch_meta);
  g_assert_nonnull(first);
  g_assert_nonnull(second);
  auto* frame = nvds_acquire_frame_meta_from_pool(first.get());
  g_assert_nonnull(frame);
  nvds_add_frame_meta_to_batch(first.get(), frame);
  g_assert_null(hm::UserApplicationPayload::get_payload<Payload>(frame));
  auto* original = hm::UserApplicationPayload::create_and_add<Payload>(frame, lifetime, "camera");
  g_assert_true(hm::UserApplicationPayload::get_payload<Payload>(frame) == original);
  g_assert_null(hm::UserApplicationPayload::get_payload<OtherPayload>(frame));

  nvds_copy_frame_meta_list(first->frame_meta_list, second.get());
  g_assert_cmpuint(second->num_frames_in_batch, ==, 1);
  const auto* other_frame = static_cast<NvDsFrameMeta*>(second->frame_meta_list->data);
  const auto* copy = hm::UserApplicationPayload::get_payload<Payload>(other_frame);
  g_assert_nonnull(copy);
  g_assert_true(original != copy);
  g_assert_cmpuint(lifetime.copies, ==, 1);
  original->value = "changed";
  g_assert_cmpstr(copy->value.c_str(), ==, "camera");

  if (release_source_first) {
    first.reset();
    g_assert_cmpstr(copy->value.c_str(), ==, "camera");
  } else {
    second.reset();
    g_assert_cmpstr(original->value.c_str(), ==, "changed");
  }
  g_assert_cmpuint(lifetime.destroyed, ==, 1);
  first.reset();
  second.reset();
  g_assert_cmpuint(lifetime.destroyed, ==, 2);
}
} // namespace

int main() {
  TestCopyAndRelease(true);
  TestCopyAndRelease(false);
  return 0;
}
