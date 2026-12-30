#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// An MP4 written by hand, for tests of code that reads sample tables and copies samples. No encoder
// made its samples and no decoder takes them: each is a run of NAL units, or a sound frame, of
// made-up bytes. Every byte is the test's own, and a host whose ffmpeg cannot encode, the Jetson
// among them, has such a file all the same. Its shape is that of a file ffmpeg writes from an
// encoder without B frames: 30 pictures a second on a time scale of 15360, AAC-sized frames at
// 48000 with one frame of priming that the sound's edit passes over.
namespace hm::media::test {

// The sequence parameter set of the hand-made HEVC stream: laid out as the codec lays one out, as far
// as what it says of the pictures a decoder holds, and bits of no meaning after that.
struct SyntheticSps {
  // How many pictures a decoder may hold back to show them later, a sub-layer: the stream has as
  // many sub-layers as this has numbers.
  std::vector<uint32_t> reorder = {0};
  // Whether the set states that number for each sub-layer, or for the highest alone.
  bool each_sub_layer = true;
  // The sub-layers below the highest that state a profile, and a level, of their own: bit i for sub-layer i.
  uint32_t sub_layer_profiles = 0, sub_layer_levels = 0;
  // The stream's profile, and the profiles a decoder of it also decodes, a bit each.
  uint32_t profile = 1, compatibility = 0x60000000;
  // Whether the sub-layers nest: the last bit of the set's first byte.
  bool nesting = true;
  // A cropping window, and the chroma format: with 3 the set holds one flag more.
  bool conformance_window = false;
  uint32_t chroma_format = 1;
  // The layer the set is for. A player decodes layer 0.
  uint32_t layer = 0;
  // The set's bytes as they are, for a test that wants a set that is none. Empty: the set above.
  std::string raw;
};

struct SyntheticMp4 {
  bool hevc = false;
  // The sequence parameter sets of an HEVC stream's sample description: one, unless a test names more.
  std::vector<SyntheticSps> sequence_sets = {SyntheticSps{}};
  // The movie box before the media, as in a published archive; after it, as in a working file.
  bool index_first = false;
  uint32_t pictures = 360;
  // The NAL unit type of each picture's slice. Without one, every tenth picture is a key picture:
  // an IDR picture in H.264 (5); in HEVC an IDR picture (20) for the first and CRA pictures (21)
  // after it. Every other picture is an ordinary one (1).
  std::function<int(uint32_t)> slice;
  // The sync samples, from 0. Without them, every picture whose slice is a key picture's.
  std::vector<uint32_t> sync;
  // Presentation time less decode time, picture by picture and around again. None: no such table.
  std::vector<int32_t> composition_offsets;
  bool sound = true;
  // A third track, which is neither pictures nor sound: its handler says so, and it has no tables.
  bool other_track = false;
  // How far into the movie the pictures begin: an empty edit of that length before the video's own.
  uint32_t video_starts_ms = 0;
  // The bytes of the length before each NAL unit: 4 as encoders write them, or 1 or 2.
  int nal_length_size = 4;
  // The NAL units that stand before a picture's slice, each a type and the length of its body. Without
  // this, the first picture of an H.264 stream has a unit of supplemental information before its slice
  // and no other picture has any.
  std::function<std::vector<std::pair<int, size_t>>(uint32_t)> before;

  int SliceOf(uint32_t picture) const {
    if (slice)
      return slice(picture);
    if (picture % 10 != 0)
      return 1;
    return !hevc ? 5 : picture == 0 ? 20 : 21;
  }
};

namespace synthetic {
inline std::string Big(uint64_t value, size_t width) {
  std::string bytes(width, '\0');
  for (size_t i = 0; i < width; ++i)
    bytes[i] = static_cast<char>(value >> (8 * (width - 1 - i)));
  return bytes;
}
inline std::string Words(const std::vector<uint64_t>& values) {
  std::string bytes;
  for (const uint64_t value : values)
    bytes += Big(value, 4);
  return bytes;
}
inline std::string Boxed(const char* type, const std::string& payload) {
  return Big(payload.size() + 8, 4) + type + payload;
}
// Bytes that differ from sample to sample and are the same from run to run.
inline std::string Filling(uint32_t seed, size_t count) {
  std::string bytes(count, '\0');
  uint32_t state = seed * 2654435761u + 12345;
  for (char& byte : bytes) {
    state = state * 1664525u + 1013904223u;
    // Never a zero, so that no filling looks like the start of a length.
    byte = static_cast<char>(1 + (state >> 24) % 255);
  }
  return bytes;
}
inline std::string Unit(int length_size, const std::string& header, const std::string& body) {
  return Big(header.size() + body.size(), static_cast<size_t>(length_size)) + header + body;
}
// The bits of a parameter set, written one field after the other.
class Fields {
 public:
  void Put(uint64_t value, int count) {
    for (int bit = count - 1; bit >= 0; --bit)
      bits_.push_back(bit < 64 && ((value >> bit) & 1) != 0);
  }
  // The code that writes small numbers short: zero bits, as many as the number plus one has bits
  // after its first, then the number plus one.
  void Counted(uint32_t value) {
    const uint64_t coded = uint64_t{value} + 1;
    int after_first = 0;
    while ((coded >> after_first) > 1)
      ++after_first;
    Put(0, after_first);
    Put(coded, after_first + 1);
  }
  // The fields as a unit's payload: a one bit closes them, zero bits fill the last byte, and a byte
  // of 3 stands after two bytes of zero wherever a byte of 0 to 3 would follow them.
  std::string Payload() const {
    std::vector<bool> bits = bits_;
    bits.push_back(true);
    while (bits.size() % 8 != 0)
      bits.push_back(false);
    std::string payload;
    int zeros = 0;
    for (size_t at = 0; at < bits.size(); at += 8) {
      unsigned byte = 0;
      for (size_t bit = 0; bit < 8; ++bit)
        byte = (byte << 1) | (bits[at + bit] ? 1u : 0u);
      if (zeros == 2 && byte <= 3) {
        payload.push_back(3);
        zeros = 0;
      }
      payload.push_back(static_cast<char>(byte));
      zeros = byte == 0 ? zeros + 1 : 0;
    }
    return payload;
  }

 private:
  std::vector<bool> bits_;
};
} // namespace synthetic

// The set as a NAL unit: its two header bytes and its payload.
inline std::string MakeSyntheticSps(const SyntheticSps& sps) {
  if (!sps.raw.empty())
    return sps.raw;
  synthetic::Fields fields;
  const auto highest = static_cast<uint32_t>(sps.reorder.size()) - 1;
  // Profile and tier, as the stream states them and as a sub-layer states its own: 88 bits. A level
  // follows them.
  const auto profile = [&] {
    fields.Put(sps.profile, 8); // no profile space, the main tier, the profile
    fields.Put(sps.compatibility, 32);
    fields.Put(0x9, 4); // progressive frames
    fields.Put(0, 44);
  };
  fields.Put(0, 4); // the video parameter set's number
  fields.Put(highest, 3);
  fields.Put(sps.nesting ? 1 : 0, 1);
  profile();
  fields.Put(93, 8); // level 3.1
  for (uint32_t layer = 0; layer < highest; ++layer) {
    fields.Put((sps.sub_layer_profiles >> layer) & 1, 1);
    fields.Put((sps.sub_layer_levels >> layer) & 1, 1);
  }
  if (highest > 0)
    fields.Put(0, 2 * static_cast<int>(8 - highest));
  for (uint32_t layer = 0; layer < highest; ++layer) {
    if ((sps.sub_layer_profiles >> layer) & 1)
      profile();
    if ((sps.sub_layer_levels >> layer) & 1)
      fields.Put(90, 8);
  }
  fields.Counted(0); // the set's number
  fields.Counted(sps.chroma_format);
  if (sps.chroma_format == 3)
    fields.Put(0, 1);
  fields.Counted(160);
  fields.Counted(96);
  fields.Put(sps.conformance_window ? 1 : 0, 1);
  if (sps.conformance_window)
    for (const uint32_t side : {0u, 1u, 0u, 9u})
      fields.Counted(side);
  fields.Counted(0); // eight bits of luma
  fields.Counted(0); // and of chroma
  fields.Counted(4); // the picture order count's low bits: eight
  fields.Put(sps.each_sub_layer ? 1 : 0, 1);
  for (uint32_t layer = sps.each_sub_layer ? 0 : highest; layer <= highest; ++layer) {
    fields.Counted(sps.reorder[layer] + 3); // pictures in the decoder's buffer, less one
    fields.Counted(sps.reorder[layer]);
    fields.Counted(0); // no bound on how late a picture is shown
  }
  // What follows in a set is not read by anything here. Read as more of the numbers before it, these
  // bits would be a 0, a 30 and a 0.
  fields.Put(0x43f, 11);
  const std::string header{
      static_cast<char>((33 << 1) | (sps.layer >> 5)), static_cast<char>(((sps.layer & 31) << 3) | 1)};
  return header + fields.Payload();
}

inline std::string MakeSyntheticMp4(const SyntheticMp4& shape) {
  using namespace synthetic;
  const uint32_t ticks = 512, scale = 15360, rate = 48000, frame_ticks = 1024;
  // The sound covers the pictures and has one frame more, the priming.
  const uint32_t frame_count = shape.sound ? (shape.pictures * 25 + 15) / 16 + 1 : 0;
  std::vector<std::string> pictures, frames;
  std::vector<uint32_t> sync = shape.sync;
  for (uint32_t i = 0; i < shape.pictures; ++i) {
    const int type = shape.SliceOf(i);
    const bool key = shape.hevc ? type >= 16 && type <= 21 : type == 5;
    if (shape.sync.empty() && key)
      sync.push_back(i);
    const std::string header = shape.hevc ? std::string{static_cast<char>(type << 1), 1}
                                          : std::string{static_cast<char>((key ? 0x60 : 0x40) | type)};
    std::string sample;
    if (shape.before) {
      for (const auto& [unit, body] : shape.before(i))
        sample += Unit(
            shape.nal_length_size,
            shape.hevc ? std::string{static_cast<char>(unit << 1), 1} : std::string{static_cast<char>(unit)},
            Filling(7919 + i * 64 + static_cast<uint32_t>(unit), body));
    } else if (i == 0 && !shape.hevc) {
      // The first picture of an H.264 stream brings a unit of supplemental information before its slice.
      sample += Unit(shape.nal_length_size, std::string{6}, Filling(7919, 23));
    }
    // Key pictures are the larger ones, as far as a length of one byte lets them be.
    const size_t body = key ? (shape.nal_length_size == 1 ? 100 : 300) + i * 13 % 97 : 60 + i * 29 % 151;
    sample += Unit(shape.nal_length_size, header, Filling(i, body));
    pictures.push_back(sample);
  }
  for (uint32_t i = 0; i < frame_count; ++i)
    frames.push_back(Filling(100000 + i, 90 + i * 31 % 173));

  // Ten pictures, then sixteen frames, and again; what is left of the sound goes last.
  struct Chunk {
    bool video;
    uint32_t first, count;
  };
  std::vector<Chunk> chunks;
  for (uint32_t picture = 0, frame = 0; picture < shape.pictures || frame < frame_count;) {
    if (picture < shape.pictures) {
      const uint32_t count = std::min<uint32_t>(10, shape.pictures - picture);
      chunks.push_back({true, picture, count});
      picture += count;
    }
    if (frame < frame_count) {
      const uint32_t count =
          picture < shape.pictures ? std::min<uint32_t>(16, frame_count - frame) : frame_count - frame;
      chunks.push_back({false, frame, count});
      frame += count;
    }
  }
  std::string media;
  for (const Chunk& chunk : chunks)
    for (uint32_t i = 0; i < chunk.count; ++i)
      media += (chunk.video ? pictures : frames)[chunk.first + i];

  const uint32_t video_ticks = shape.pictures * ticks, sound_ticks = frame_count * frame_ticks;
  const uint32_t video_ms = static_cast<uint32_t>(uint64_t{video_ticks} * 1000 / scale);
  const std::string matrix = Words({0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000});
  const auto track = [&](bool video, uint64_t media_at) {
    const std::vector<std::string>& samples = video ? pictures : frames;
    std::string sizes = Words({0, 0, samples.size()}), offsets, in_chunks;
    uint64_t at = media_at;
    uint32_t chunk_count = 0, runs = 0, previous = 0;
    for (const Chunk& chunk : chunks) {
      if (chunk.video == video) {
        offsets += Big(at, 4);
        ++chunk_count;
        if (chunk.count != previous) {
          in_chunks += Words({chunk_count, chunk.count, 1});
          previous = chunk.count;
          ++runs;
        }
      }
      for (uint32_t i = 0; i < chunk.count; ++i)
        at += (chunk.video ? pictures : frames)[chunk.first + i].size();
    }
    for (const std::string& sample : samples)
      sizes += Big(sample.size(), 4);
    std::string entry;
    if (video && !shape.hevc) {
      // AVC configuration: version, profile, compatibility, level, four-byte lengths, one sequence
      // and one picture parameter set.
      const std::string record =
          std::string{
              1, 0x42, 0, 0x1e, static_cast<char>(0xfc | (shape.nal_length_size - 1)), static_cast<char>(0xe1)} +
          Big(4, 2) + std::string{0x67, 0x42, 0, 0x1e} + std::string{1} + Big(2, 2) +
          std::string{0x68, static_cast<char>(0xce)};
      entry = Boxed(
          "avc1",
          std::string(6, '\0') + Big(1, 2) + std::string(16, '\0') + Big(160, 2) + Big(96, 2) +
              Words({0x480000, 0x480000, 0}) + Big(1, 2) + std::string(32, '\0') + Big(24, 2) + Big(0xffff, 2) +
              Boxed("avcC", record));
    } else if (video) {
      // HEVC configuration: 22 bytes that end in four-byte lengths, then the video, sequence and
      // picture parameter sets, an array each.
      std::string record(22, '\0');
      record[0] = 1;
      record[21] = static_cast<char>(shape.nal_length_size - 1);
      record += std::string{3};
      // The video and the picture parameter set are three bytes that nothing reads; the sequence
      // parameter sets are ones a reader of their fields can read.
      for (const int type : {32, 33, 34}) {
        std::vector<std::string> sets;
        if (type == 33)
          for (const SyntheticSps& sps : shape.sequence_sets)
            sets.push_back(MakeSyntheticSps(sps));
        else
          sets.push_back(std::string{static_cast<char>(type << 1), 1, 0x55});
        record += std::string{static_cast<char>(0x80 | type)} + Big(sets.size(), 2);
        for (const std::string& set : sets)
          record += Big(set.size(), 2) + set;
      }
      entry = Boxed(
          "hvc1",
          std::string(6, '\0') + Big(1, 2) + std::string(16, '\0') + Big(160, 2) + Big(96, 2) +
              Words({0x480000, 0x480000, 0}) + Big(1, 2) + std::string(32, '\0') + Big(24, 2) + Big(0xffff, 2) +
              Boxed("hvcC", record));
    } else {
      entry = Boxed(
          "mp4a",
          std::string(6, '\0') + Big(1, 2) + std::string(8, '\0') + Big(2, 2) + Big(16, 2) + Big(0, 4) +
              Big(uint64_t{rate} << 16, 4) + Boxed("esds", Words({0}) + std::string{3, 0}));
    }
    std::string table = Boxed("stsd", Words({0, 1}) + entry) +
        Boxed("stts", Words({0, 1, samples.size(), video ? ticks : frame_ticks}));
    if (video) {
      std::string list = Words({0, sync.size()});
      for (const uint32_t sample : sync)
        list += Big(sample + 1, 4);
      table += Boxed("stss", list);
    }
    if (video && !shape.composition_offsets.empty()) {
      std::string offsets_of = Words({0x01000000, shape.pictures});
      for (uint32_t i = 0; i < shape.pictures; ++i)
        offsets_of +=
            Words({1, static_cast<uint32_t>(shape.composition_offsets[i % shape.composition_offsets.size()])});
      table += Boxed("ctts", offsets_of);
    }
    table += Boxed("stsc", Words({0, runs}) + in_chunks) + Boxed("stsz", sizes) +
        Boxed("stco", Words({0, chunk_count}) + offsets);
    const std::string information = (video ? Boxed("vmhd", Words({1, 0, 0})) : Boxed("smhd", Words({0, 0}))) +
        Boxed("dinf", Boxed("dref", Words({0, 1}) + Boxed("url ", Words({1})))) + Boxed("stbl", table);
    const std::string in_media =
        Boxed(
            "mdhd",
            Words({0, 0, 0, video ? scale : rate, video ? video_ticks : sound_ticks}) + Big(0x55c4, 2) + Big(0, 2)) +
        Boxed("hdlr", Words({0, 0}) + (video ? "vide" : "soun") + std::string(12, '\0') + "Handler" + '\0') +
        Boxed("minf", information);
    return Boxed(
        "trak",
        Boxed(
            "tkhd",
            Words({3, 0, 0, video ? 1u : 2u, 0, video_ms, 0, 0}) + Big(0, 2) + Big(0, 2) + Big(video ? 0 : 0x100, 2) +
                Big(0, 2) + matrix + Words({video ? 160u << 16 : 0, video ? 96u << 16 : 0})) +
            Boxed(
                "edts",
                Boxed(
                    "elst",
                    video && shape.video_starts_ms > 0
                        ? Words({0, 2, shape.video_starts_ms, 0xffffffff, 0x10000, video_ms, 0, 0x10000})
                        : Words({0, 1, video_ms, video ? 0u : frame_ticks, 0x10000}))) +
            Boxed("mdia", in_media));
  };
  // A track of another kind, as a camera's timecode track is one: a header, a handler, nothing to read.
  const std::string other = Boxed(
      "trak",
      Boxed("tkhd", Words({3, 0, 0, 3, 0, video_ms, 0, 0}) + Words({0, 0}) + matrix + Words({0, 0})) +
          Boxed(
              "mdia",
              Boxed("mdhd", Words({0, 0, 0, 1000, video_ms}) + Big(0x55c4, 2) + Big(0, 2)) +
                  Boxed("hdlr", Words({0, 0}) + "tmcd" + std::string(12, '\0') + "Handler" + '\0') +
                  Boxed("minf", "")));
  const auto movie = [&](uint64_t media_at) {
    return Boxed(
        "moov",
        Boxed(
            "mvhd",
            Words({0, 0, 0, 1000, video_ms, 0x10000}) + Big(0x100, 2) + std::string(10, '\0') + matrix +
                std::string(24, '\0') + Words({3})) +
            track(true, media_at) + (shape.sound ? track(false, media_at) : std::string()) +
            (shape.other_track ? other : std::string()));
  };
  const std::string type =
      Boxed("ftyp", std::string("isom") + Big(0x200, 4) + "isomiso2" + (shape.hevc ? "hvc1" : "avc1") + "mp41");
  if (shape.index_first)
    return type + movie(type.size() + movie(0).size() + 8) + Boxed("mdat", media);
  return type + Boxed("free", "") + Boxed("mdat", media) + movie(type.size() + 16);
}

} // namespace hm::media::test
