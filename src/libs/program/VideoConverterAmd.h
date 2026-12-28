#pragma once

// A ROCm build has one video converter, `dsxvideoconvert` on HIP, and a saved configuration names either of
// the schema's two (VideoConverter.h): the bundled structural file and a game saved on an NVIDIA GPU say
// `nvvideoconvert`. Until a program says otherwise each name answers itself, as in NVIDIA's build, so that
// the tests of the shared parts and the AMD launcher read what they always read.
namespace hm::deepstream {

// From this call on `dsxvideoconvert` serves both saved names: normalize_video_converter_element_name
// answers it for either, and says so once, on the standard error, the first time it answers it for
// NVIDIA's. The saved word stays what it is. The one application's start-up for AMD calls this for a
// launch that goes on, before a configuration is read; nothing else calls it, and nothing takes it back.
void UseOneVideoConverter();

} // namespace hm::deepstream
