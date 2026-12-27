// NVIDIA's side of the factory table (FactoryTable.h): the factories of DeepStream's build, each by
// the name its caller had before it asked here. Three are macros of deepstream_config.h, two that
// the SDK's sample has and the field mask's, which is this repository's; one is the converter's
// name of program/VideoConverter.h; and two were written out where they were used.
#include "src/apps/apps-common/FactoryTable.h"

#include "hstream/src/apps/apps-common/deepstream_config.h"

namespace hm::factories {

const char* SourceBatchDemux() {
  return NVDS_ELEM_STREAM_DEMUX;
}

const char* FieldMask() {
  return NVDS_ELEM_DSFIELDMASK_ELEMENT;
}

const char* H264ArchiveEncoder() {
  return "nvv4l2h264enc";
}

const char* SinkWithItsOwnWindow() {
  return NVDS_ELEM_SINK_3D;
}

const char* DefaultVideoConverter() {
  return hm::deepstream::kNvVideoConvertElement;
}

const char* PlayerAnalytics() {
  return "hmplayeranalytics";
}

} // namespace hm::factories
