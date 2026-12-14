#include "hstream/src/libs/common/Surface.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

// The view of one surface of the batch layer, and the list of surfaces: what
// each reports of a surface's description, the list's order and its way
// round, and which memory the list frees. The last needs a GPU.

namespace {
using hm::surface::Surface;
using hm::surface::SurfaceList;

void Check(bool valid, const std::string& message) {
  if (valid)
    return;
  std::cerr << message << std::endl;
  std::_Exit(1);
}

void View() {
  NvBufSurfaceParams params{};
  params.width = 12;
  params.height = 7;
  params.pitch = 64;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.dataPtr = &params;
  Surface surface(&params);
  Check(surface.width() == 12 && surface.height() == 7 && surface.pitch() == 64, "a view's size is not its surface's");
  Check(surface.bytes_per_pixel() == 4, "RGBA is not four bytes a pixel");
  Check(surface.pitch_width() == 16, "a row of 64 bytes is not 16 pixels of four");
  Check(surface.size() == 64 * 7, "a surface's bytes are not its rows times their length");
  Check(
      surface.dataptr() == &params && surface.get() == &params && surface.get_mutable() == &params, "a view's memory");
  Check(surface->width == 12, "a view does not lead to its surface's description");
  const hm::BBox box = surface.bbox();
  Check(box.left == 0 && box.top == 0 && box.width() == 12 && box.height() == 7, "a view's box is not its surface's");
  Check(surface.get_image_format() == IMAGE_RGBA8, "RGBA is not the RGBA image format");
  for (const NvBufSurfaceColorFormat packed :
       {NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709,
        NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020,
        NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709,
        NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020}) {
    params.colorFormat = packed;
    Check(surface.bytes_per_pixel() == 4, "a packed format of ten bits is not four bytes a pixel");
  }
  params.colorFormat = NVBUF_COLOR_FORMAT_NV12;
  Check(surface.get_image_format() == IMAGE_NV12, "NV12 is not the NV12 image format");
}

void List() {
  // A batch of one, so that the list grows past what it set aside as surfaces are added.
  SurfaceList list(3, 1);
  Check(list.empty() && list.size() == 0, "a new list is not empty");
  Check(!(list.begin() != list.end()), "an empty list's first place is not its last");
  bool thrown = false;
  try {
    (void)*list.begin();
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  Check(thrown, "an empty list gave a surface");

  uint8_t first[8], second[8], third[8];
  list.add_surface(first, 12, 7, 64);
  list.add_surface(second, 20, 9, 80, 4);
  const NvBufSurface* batch = list;
  Check(batch->gpuId == 3 && batch->batchSize == 1 && batch->numFilled == 1, "the list's batch is not as it was made");
  Check(batch->memType == NVBUF_MEM_CUDA_DEVICE, "the list's batch is not device memory");
  Check(batch->surfaceList == list[0].get(), "the list's batch does not start at its first surface");
  Check(list.size() == 2 && !list.empty(), "a list of two is not two");

  const NvBufSurfaceParams& params = *list[1].get();
  Check(params.width == 20 && params.height == 9 && params.pitch == 80, "a surface added by its size has another");
  Check(
      params.colorFormat == NVBUF_COLOR_FORMAT_RGBA && params.layout == NVBUF_LAYOUT_PITCH,
      "a surface added is not RGBA in rows");
  Check(params.dataPtr == second && params.dataSize == 80 * 9, "a surface added has other memory");
  Check(
      params.planeParams.num_planes == 1 && params.planeParams.width[0] == 20 && params.planeParams.height[0] == 9 &&
          params.planeParams.pitch[0] == 80 && params.planeParams.psize[0] == 80 * 9 &&
          params.planeParams.bytesPerPix[0] == 4,
      "a surface added has another plane");

  // A surface added by its description, and one added by its view.
  NvBufSurfaceParams described{};
  described.width = 5;
  described.height = 3;
  described.pitch = 20;
  described.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  described.dataPtr = third;
  // The whole description is taken, to its last field.
  described.planeParams.num_planes = 1;
  described.planeParams.psize[0] = 60;
  described.mappedAddr.addr[0] = second;
  described._reserved[STRUCTURE_PADDING - 1] = first;
  list.add_surface(&described);
  Check(list.size() == 3 && list[2].width() == 5 && list[2].dataptr() == third, "a surface added by its description");
  Check(
      list[2]->planeParams.psize[0] == 60 && list[2]->mappedAddr.addr[0] == second &&
          list[2]->_reserved[STRUCTURE_PADDING - 1] == first,
      "a surface added by its description lost the end of it");
  Check(batch->surfaceList == list[0].get(), "the list's batch lost its first surface as the list grew");

  // A pass over the list is each surface once, in order. A place taken past
  // the last surface goes round to the first.
  int passed = 0;
  for (Surface surface : list) {
    Check(passed < 3 && surface.get() == list[passed].get(), "a pass over a list is out of order");
    ++passed;
  }
  Check(passed == 3, "a pass over a list of three is not three surfaces");
  auto place = list.begin();
  for (int turn = 0; turn < 7; ++turn, ++place)
    Check((*place).get() == list[turn % 3].get(), "the way round a list is out of order");
  auto before = place++;
  Check(
      (*before).get() == list[7 % 3].get() && (*place).get() == list[8 % 3].get(),
      "a step that gives the place before");

  // A list made from a batch has the batch's surfaces, and owns none.
  NvBufSurfaceParams two[2] = {described, described};
  two[1].width = 6;
  NvBufSurface source{};
  source.batchSize = 2;
  source.numFilled = 2;
  source.surfaceList = two;
  SurfaceList copy(&source);
  Check(
      copy.size() == 2 && copy[0].width() == 5 && copy[1].width() == 6, "a list made from a batch has other surfaces");
  copy.add_surface(list[1]);
  Check(copy.size() == 3 && copy[2].dataptr() == second, "a surface added by its view");

  list.clear();
  Check(list.empty(), "a cleared list is not empty");
}

// A list frees the memory of the surfaces it was told it owns, and no other:
// not one added without that, not one added by its description, and not one
// that came with the batch a list was made from.
void Ownership() {
  void* owned = nullptr;
  void* kept = nullptr;
  void* described = nullptr;
  void* batched = nullptr;
  Check(hm::gpu::AllocateDeviceReady(&owned, 4096) == cudaSuccess && owned, "allocation failed");
  Check(hm::gpu::AllocateDeviceReady(&kept, 4096) == cudaSuccess && kept, "allocation failed");
  Check(hm::gpu::AllocateDeviceReady(&described, 4096) == cudaSuccess && described, "allocation failed");
  Check(hm::gpu::AllocateDeviceReady(&batched, 4096) == cudaSuccess && batched, "allocation failed");
  NvBufSurfaceParams params{};
  params.width = 8;
  params.height = 8;
  params.pitch = 32;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  {
    SurfaceList list(0, 2);
    list.add_surface(owned, 8, 8, 32, 4, /*owns=*/true);
    list.add_surface(kept, 8, 8, 32, 4);
    params.dataPtr = described;
    list.add_surface(&params);
  }
  {
    params.dataPtr = batched;
    NvBufSurface batch{};
    batch.batchSize = 1;
    batch.numFilled = 1;
    batch.surfaceList = &params;
    SurfaceList list(&batch);
    Check(list.size() == 1 && list[0].dataptr() == batched, "a list made from a batch of one");
  }
  Check(hm::gpu::FreeDeviceReady(owned) != cudaSuccess, "a list left the memory it owned");
  Check(hm::gpu::FreeDeviceReady(kept) == cudaSuccess, "a list freed memory it did not own");
  Check(
      hm::gpu::FreeDeviceReady(described) == cudaSuccess,
      "a list freed the memory of a surface added by its description");
  Check(hm::gpu::FreeDeviceReady(batched) == cudaSuccess, "a list freed the memory of the batch it was made from");
}

} // namespace

int main() {
  View();
  List();
  Ownership();
  return 0;
}
