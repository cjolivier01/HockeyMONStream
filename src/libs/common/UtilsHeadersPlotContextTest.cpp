// PlotContext.h first: see UtilsHeadersTest.cpp.
#include "hstream/src/libs/common/PlotContext.h"

namespace hm::utils_headers {

bool PlotContextComesWithUtils() {
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  if (!frame)
    return false;
  nvds_add_frame_meta_to_batch(batch, frame);
  {
    // One rectangle, written to the frame's display metadata when the context goes.
    hm::utils::PlotContext plot(frame);
    plot.plot_rect(hm::BBox(10, 20, 110, 70), 3, hm::utils::ColorRGB{255, 0, 0});
  }
  const auto* drawn =
      frame->display_meta_list ? static_cast<const NvDsDisplayMeta*>(frame->display_meta_list->data) : nullptr;
  const bool ok = drawn && drawn->num_rects == 1 && drawn->rect_params[0].left == 10 &&
      drawn->rect_params[0].top == 20 && drawn->rect_params[0].width == 100 && drawn->rect_params[0].height == 50 &&
      drawn->rect_params[0].border_width == 3;
  nvds_destroy_batch_meta(batch);
  return ok;
}

} // namespace hm::utils_headers
