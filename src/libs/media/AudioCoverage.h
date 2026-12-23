#pragma once

#include <algorithm>
#include <cstdint>

namespace hm::media {
// How much of an AudioPlaylist goes with one picture, for an output that presents the picture only once it
// has the audio up to the picture's end (common/PacedPlayback).
//
// A timeline begins where AudioPlaylist::Seek(origin) puts it: at the sample nearest `origin`, which is the
// timeline's sample zero. Its pictures are timed from its start, and `end` below is where one of them ends, in
// nanoseconds from that start. `rate` is the playlist's sample rate.
//
// AudioPlaylist::ReadUntil(origin + end) reads to the sample nearest the picture's end, so the audio a picture
// is given can stop short of it by a part of a sample. At 60000/1001 pictures a second and 48 kHz a picture is
// 800.8 samples long: a timeline's first is given 800 at one place in five, 16.7 us short. The next picture's audio
// begins with the sample that was left, so an archive holds the same samples either way. An output that waits
// for a picture's audio would wait for the next picture's.

// How many of the timeline's samples begin before `end`: the count up to the first sample boundary at or
// past it. Audio of that length covers the picture and runs less than one sample past its end.
inline int64_t CoveringAudioSamples(int64_t end, int rate) {
  return static_cast<int64_t>((static_cast<__int128>(end) * rate + 999999999) / 1000000000);
}

// The watermark with which AudioPlaylist::ReadUntil reads the timeline to that count. It is never earlier
// than origin + end, so a read to it can follow a read to that watermark, and for pictures longer than a
// sample and a half it is no later than the next picture's.
inline int64_t CoveringAudioWatermark(int64_t origin, int64_t end, int rate) {
  // The timeline's first sample, as AudioPlaylist::Seek rounds its origin.
  const auto first = (static_cast<__int128>(origin) * rate + 500000000) / 1000000000;
  // The time of the sample the audio runs to. ReadUntil reads to the sample nearest its watermark: this one.
  const auto time = (first + CoveringAudioSamples(end, rate)) * 1000000000 / rate;
  return static_cast<int64_t>(std::max<__int128>(time, static_cast<__int128>(origin) + end));
}
} // namespace hm::media
