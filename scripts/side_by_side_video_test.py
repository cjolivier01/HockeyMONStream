"""Check geometry and actual FFmpeg frame pairing, trimming and audio duration."""

from array import array
import contextlib
from fractions import Fraction
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import side_by_side_video as side


SCRIPT = Path(side.__file__).resolve()


def run(*args):
  return subprocess.run(args, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


class LayoutTest(unittest.TestCase):
  def video(self, width, height):
    return side.Video(width, height, Fraction(30), False, 10)

  def test_native_4k_pair_and_8k_cap(self):
    self.assertEqual(side.layout([self.video(3840, 2160)] * 2, (7680, 4320)),
                     (3840, 2160, [(3840, 2160)] * 2))
    self.assertEqual(side.layout([self.video(7680, 4320)] * 2, (7680, 4320)),
                     (3840, 2160, [(3840, 2160)] * 2))

  def test_portrait_and_landscape_fit_without_enlarging(self):
    width, height, sizes = side.layout([self.video(1920, 1080), self.video(720, 1280)], (7680, 4320))
    self.assertEqual((width, height, sizes), (1920, 1280, [(1920, 1080), (720, 1280)]))
    width, height, sizes = side.layout([self.video(8000, 10000)] * 2, (7680, 4320))
    self.assertLessEqual(width * 2, 7680)
    self.assertEqual(height, 4320)
    for fitted_width, fitted_height in sizes:
      self.assertAlmostEqual(fitted_width / fitted_height, 0.8, places=3)

  def test_hardware_failure_falls_back_but_explicit_request_fails(self):
    args = side.parse_args(["left.mp4", "right.mp4", "output.mp4"])
    # A driver failure can exit without stderr. It must still trigger fallback.
    with mock.patch.object(side.subprocess, "run", return_value=subprocess.CompletedProcess([], 1, "", "")):
      encoder, options = side.encoder_options(args, 7680, 2160, Fraction(30))
      self.assertEqual(encoder, "CPU H.264")
      self.assertIn("veryfast", options)
      args.encoder = "nvenc"
      with self.assertRaisesRegex(ValueError, "NVIDIA encoding is unavailable"):
        side.encoder_options(args, 7680, 2160, Fraction(30))


@unittest.skipUnless(shutil.which("ffmpeg") and shutil.which("ffprobe"), "FFmpeg is required for integration checks")
class EncodingTest(unittest.TestCase):
  @classmethod
  def setUpClass(cls):
    cls.temporary = tempfile.TemporaryDirectory()
    cls.directory = Path(cls.temporary.name)
    cls.left = cls.directory / "left clip.mp4"
    cls.right = cls.directory / "right clip.mp4"
    cls.slow = cls.directory / "slow.mp4"
    for path, width, fps, duration, audio in ((cls.left, 64, 10, 2, True),
                                             (cls.right, 32, 10, 3, False),
                                             (cls.slow, 32, 5, 2, False)):
      command = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i",
                 f"nullsrc=s={width}x48:r={fps}:d={duration},geq=lum='16+N*8':cb=128:cr=128"]
      if audio:
        command += ["-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=0.5", "-c:a", "aac"]
      run(*command, "-c:v", "libx264", "-crf", "0", "-preset", "ultrafast", "-pix_fmt", "yuv420p", str(path))

  @classmethod
  def tearDownClass(cls):
    cls.temporary.cleanup()

  def encode(self, name, *options, left=None, right=None):
    output = self.directory / name
    run(sys.executable, str(SCRIPT), str(left or self.left), str(right or self.right), str(output),
        "--encoder", "cpu", "--crf", "0", "--preset", "ultrafast", *options)
    info = json.loads(run("ffprobe", "-v", "error", "-count_frames", "-show_streams", "-of", "json", str(output)).stdout)
    return output, info["streams"]

  def test_trim_pairs_frames_and_pads_mismatched_aspect(self):
    output, streams = self.encode("trim.mp4", "--start", "00:00.5", "--duration", "1")
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    self.assertEqual((video["width"], video["height"], int(video["nb_read_frames"])), (128, 48, 10))
    frames = run("ffmpeg", "-v", "error", "-i", str(output), "-an", "-f", "rawvideo", "-pix_fmt", "yuv444p", "-").stdout
    frame_bytes = 128 * 48 * 3
    for frame in range(10):
      y = frames[frame * frame_bytes:(frame + 1) * frame_bytes]
      # Both views must show source frame 5..14, with black beside the narrow right view.
      self.assertEqual(y[24 * 128 + 32], 16 + (frame + 5) * 8)
      self.assertEqual(y[24 * 128 + 96], y[24 * 128 + 32])
      self.assertEqual(y[24 * 128 + 70], 16)

  def test_whole_shorter_video_and_short_audio(self):
    _, streams = self.encode("whole.mp4")
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    audio = next(stream for stream in streams if stream["codec_type"] == "audio")
    self.assertEqual(int(video["nb_read_frames"]), 20)
    self.assertAlmostEqual(float(video["duration"]), 2, places=2)
    self.assertAlmostEqual(float(audio["duration"]), 2, delta=0.06)

  def test_padded_audio_has_an_end_past_the_shorter_video_before_ffmpeg_7_1(self):
    # FFmpeg 6.1 and 7.0 do not stop for -shortest while the padded audio has no end: for an FFmpeg before 7.1 the
    # command gives the padding one where no duration does. It is past the video's own, so that -shortest still
    # ends the output there, on a whole picture. From FFmpeg 7.1 on, and with a duration, the command is the one
    # it was.
    left, right = side.probe(self.left), side.probe(self.right)
    margin = side.PADDING_PAST_THE_VIDEO
    # FFmpeg 6.1 cuts the audio back to the video's end only within the ten seconds its -shortest buffers.
    self.assertGreaterEqual(margin, 1)
    self.assertLess(margin, 10)

    asked = []

    def limit(*options, videos=(left, right), version=(6, 1)):
      arguments = side.parse_args([str(self.left), str(self.right), str(self.directory / "dry.mp4"),
                                   "--encoder", "cpu", "--dry-run", *options])
      printed = io.StringIO()
      with mock.patch.object(side, "probe", side_effect=list(videos)), \
           mock.patch.object(side, "ffmpeg_version", return_value=version) as read, \
           contextlib.redirect_stdout(printed):
        side.run(arguments)
      asked.append(read.call_count)
      command = shlex.split(printed.getvalue().splitlines()[-1])
      self.assertIn("-shortest" if "-an" not in command else "-an", command)
      return float(command[command.index("-t") + 1]) if "-t" in command else None

    def ends_at(expected, *options, videos=(left, right)):
      value = limit(*options, videos=videos)
      self.assertIsNotNone(value, "The command names no end for its padded audio")
      self.assertAlmostEqual(value, expected, delta=0.05)

    # The left clip is two seconds of video with half a second of audio, the right one three seconds without any.
    ends_at(2 + margin)
    ends_at(1.5 + margin, "--start", "0.5")
    # A duration is the end, as before, whether it ends sooner than the padding would or later: the command
    # returns with it, and the padding's end would cut the pictures of an input whose probed end is short. The
    # version is not asked for then.
    del asked[:]
    ends_at(1, "--start", "0.5", "--duration", "1")
    ends_at(2.5, "--duration", "2.5")
    ends_at(500, "--duration", "500")
    self.assertEqual(asked, [0, 0, 0])
    # The shorter video counts whichever side it is on, and whichever side has the audio.
    ends_at(2 + margin,
            videos=(side.Video(64, 48, Fraction(10), True, 3.0), side.Video(32, 48, Fraction(10), False, 2.0)))
    for with_audio in ((side.Video(64, 48, Fraction(10), False, 3.0), side.Video(32, 48, Fraction(10), True, 2.0)),
                       (side.Video(64, 48, Fraction(10), False, 2.0), side.Video(32, 48, Fraction(10), True, 3.0))):
      ends_at(2 + margin, "--audio", "right", videos=with_audio)
    # Nothing is padded without audio, and the shorter video ends the output as before.
    self.assertIsNone(limit("--audio", "none"))
    self.assertIsNone(limit("--audio", "right"))
    self.assertEqual(limit("--audio", "none", "--duration", "1"), 1)
    # A video whose end is not known leaves the end to FFmpeg, as before.
    self.assertIsNone(limit(videos=(left, side.Video(32, 48, Fraction(10), False, None))))
    # An FFmpeg that ends the output by itself, or one that does not say what it is, gets the command as it was:
    # the end the script would name bounds the pictures too, and a probed end can be short of them.
    for version in ((7, 1), (7, 2), (8, 0), (10, 0), None):
      self.assertIsNone(limit(version=version))
      self.assertIsNone(limit("--start", "0.5", version=version))
      self.assertEqual(limit("--duration", "500", version=version), 500)
      self.assertEqual(limit("--duration", "1", version=version), 1)
    for version in ((7, 0), (6, 1), (6, 0), (5, 1), (4, 4)):
      self.assertEqual(limit(version=version), 2 + margin)
      self.assertEqual(limit("--duration", "500", version=version), 500)

  def test_ffmpeg_version_reads_the_version_line(self):
    for line, version in (
        ("ffmpeg version 6.1.1-3ubuntu5 Copyright (c) 2000-2023 the FFmpeg developers", (6, 1)),
        ("ffmpeg version n6.1.3-20-g8cb23e21a8 Copyright (c) 2000-2025 the FFmpeg developers", (6, 1)),
        ("ffmpeg version 7.0.2-3ubuntu1.1 Copyright (c) 2000-2024 the FFmpeg developers", (7, 0)),
        ("ffmpeg version 7.1.6-0+deb13u1 Copyright (c) 2000-2026 the FFmpeg developers", (7, 1)),
        ("ffmpeg version 7.1 Copyright (c) 2000-2024 the FFmpeg developers", (7, 1)),
        ("ffmpeg version 8.0.1-3ubuntu2 Copyright (c) 2000-2025 the FFmpeg developers", (8, 0)),
        ("ffmpeg version n8.0.1-17-gaecde76799-1ubuntu0.1 Copyright (c) 2000-2025", (8, 0)),
        ("ffmpeg version 4.4.2-0ubuntu0.22.04.1 Copyright (c) 2000-2021", (4, 4)),
        ("ffmpeg version 10.12 Copyright (c) 2000-2027", (10, 12)),
        ("ffmpeg version N-112345-gabcdef0123 Copyright (c) 2000-2026", None),
        ("ffmpeg version 2026-11-30-git-0123456789-full_build-www.gyan.dev Copyright (c) 2000-2026", None),
        ("", None)):
      # The lines after the first carry other versions: the compiler's and each library's.
      output = line + ("\nbuilt with gcc 13 (Ubuntu 13.2.0-23ubuntu4)\nconfiguration: --prefix=/usr"
                       "\nlibavutil      58. 29.100 / 58. 29.100\nlibavcodec     60. 31.102 / 60. 31.102\n")
      with mock.patch.object(side.subprocess, "run",
                             return_value=subprocess.CompletedProcess([], 0, output, "")) as asked:
        self.assertEqual(side.ffmpeg_version(), version, line)
      self.assertEqual(asked.call_args.args[0], ["ffmpeg", "-version"])
    # A build whose configuration line is not UTF-8 is read all the same.
    fake = self.directory / "ffmpeg"
    fake.write_text("#!/bin/sh\nprintf 'ffmpeg version 6.1.1-3ubuntu5\\nconfiguration: --prefix=/caf\\351\\n'\n")
    fake.chmod(0o755)
    with mock.patch.dict(os.environ, {"PATH": f"{self.directory}{os.pathsep}{os.environ['PATH']}"}):
      self.assertEqual(side.ffmpeg_version(), (6, 1))

  def test_the_last_picture_stays_when_the_audio_cannot_end_on_it(self):
    # 153 pictures at 60000/1001 end between two samples of 48 kHz audio. An output ended at the audio's last
    # sample before that end loses the last picture.
    ntsc = self.directory / "ntsc.mp4"
    run("ffmpeg", "-v", "error", "-f", "lavfi", "-i",
        "nullsrc=s=64x48:r=60000/1001,geq=lum='16+mod(N,200)':cb=128:cr=128",
        "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=0.5", "-frames:v", "153",
        "-c:v", "libx264", "-crf", "0", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-c:a", "aac", str(ntsc))
    _, streams = self.encode("ntsc-output.mp4", left=ntsc, right=ntsc)
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    audio = next(stream for stream in streams if stream["codec_type"] == "audio")
    self.assertEqual(int(video["nb_read_frames"]), 153)
    self.assertAlmostEqual(float(audio["duration"]), 153 * 1001 / 60000, delta=0.06)

  def test_different_rates_preserve_duration(self):
    output, streams = self.encode("mixed.mp4", "--audio", "none", right=self.slow)
    self.assertEqual(len(streams), 1)
    self.assertEqual(int(streams[0]["nb_read_frames"]), 20)
    self.assertEqual(Fraction(streams[0]["avg_frame_rate"]), 10)
    frames = run("ffmpeg", "-v", "error", "-i", str(output), "-f", "rawvideo", "-pix_fmt", "yuv444p", "-").stdout
    for frame in range(20):
      y = frames[frame * 128 * 48 * 3:]
      self.assertEqual(y[24 * 128 + 96], 16 + (frame // 2) * 8)

  def test_delayed_picture_keeps_audio_sync_and_end_time(self):
    delayed = self.directory / "delayed.mp4"
    run("ffmpeg", "-v", "error", "-f", "lavfi", "-i",
        "nullsrc=s=64x48:r=10:d=2,geq=lum='16+N*8':cb=128:cr=128",
        "-f", "lavfi", "-i", "aevalsrc='if(between(t,1.1,1.2),0.5*sin(2*PI*1000*t),0)':s=48000:d=3",
        "-filter_complex", "[0:v]setpts=PTS+1/TB[v]", "-map", "[v]", "-map", "1:a",
        "-fps_mode", "vfr", "-c:v", "libx264", "-crf", "0", "-preset", "ultrafast", "-c:a", "aac", str(delayed))
    output, streams = self.encode("delayed-output.mp4", left=delayed, right=delayed)
    self.assertEqual(int(streams[0]["nb_read_frames"]), 30)
    frames = run("ffmpeg", "-v", "error", "-i", str(output), "-an", "-f", "rawvideo", "-pix_fmt", "yuv444p", "-").stdout
    stride = 128 * 48 * 3
    # The second picture arrives at 1.1 seconds, together with the audio pulse.
    self.assertEqual(frames[10 * stride + 24 * 128 + 32], 16)
    self.assertEqual(frames[11 * stride + 24 * 128 + 32], 24)
    samples = array("h", run("ffmpeg", "-v", "error", "-i", str(output), "-vn", "-ac", "1", "-ar", "48000",
                             "-f", "s16le", "-").stdout)
    pulse = next(index for index, sample in enumerate(samples) if abs(sample) > 1000) / 48000
    self.assertAlmostEqual(pulse, 1.1, delta=0.02)
    _, streams = self.encode("delayed-trim.mp4", "--start", "2.5", "--duration", "0.3", left=delayed, right=delayed)
    self.assertEqual(int(streams[0]["nb_read_frames"]), 3)

  def test_rotation_and_sample_aspect(self):
    rotated = self.directory / "rotated.mp4"
    run("ffmpeg", "-v", "error", "-i", str(self.right), "-c", "copy", "-metadata:s:v:0", "rotate=90", str(rotated))
    _, streams = self.encode("rotation.mp4", "--audio", "right", right=rotated)
    self.assertEqual((streams[0]["width"], streams[0]["height"]), (128, 48))
    self.assertEqual(len(streams), 1)
    anamorphic = self.directory / "anamorphic.mp4"
    run("ffmpeg", "-v", "error", "-i", str(self.right), "-vf", "setsar=2", "-c:v", "libx264", str(anamorphic))
    self.assertEqual(side.probe(anamorphic).width, 64)
    _, streams = self.encode("anamorphic-output.mp4", "--audio", "none", right=anamorphic)
    self.assertEqual(streams[0]["sample_aspect_ratio"], "1:1")

  def test_protect_inputs_and_existing_output_and_reject_empty_clip(self):
    before = self.left.read_bytes()
    existing = self.directory / "existing.mp4"
    existing.write_bytes(b"Keep this output")
    for output, options in ((self.left, ["--overwrite"]), (self.right, []),
                             (existing, []),
                             (self.directory / "past-end.mp4", ["--start", "2"]),
                             (self.directory / "empty.mp4", ["--duration", "0"])):
      result = subprocess.run([sys.executable, str(SCRIPT), str(self.left), str(self.right), str(output), *options],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
      self.assertNotEqual(result.returncode, 0)
    self.assertEqual(self.left.read_bytes(), before)
    self.assertEqual(existing.read_bytes(), b"Keep this output")


if __name__ == "__main__":
  unittest.main()
