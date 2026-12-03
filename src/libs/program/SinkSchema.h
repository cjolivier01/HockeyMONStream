#pragma once

namespace hm::sink_schema {
// Values stored in pipeline.sink*.{type,container,codec,enc-type}.
inline constexpr int kFake = 1;
inline constexpr int kRender = 2;
inline constexpr int kEncodeFile = 3;
inline constexpr int kUdp = 4;
inline constexpr int kRenderDrm = 5;
inline constexpr int kMessageBroker = 6;
inline constexpr int kWebRtc = 7;
inline constexpr int kEncodeStitchedFile = 8;
inline constexpr int kEncodeProgram4KFile = 9;
inline constexpr int kEncodeProgramMobileFile = 10;

inline constexpr int kContainerMp4 = 1;
inline constexpr int kContainerMkv = 2;

inline constexpr int kCodecH264 = 1;
inline constexpr int kCodecH265 = 2;
inline constexpr int kCodecMpeg4 = 3;

inline constexpr int kHardwareEncoder = 0;
inline constexpr int kSoftwareEncoder = 1;
} // namespace hm::sink_schema
