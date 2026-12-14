# Calibration frame EXIF

Calibration stills retain camera metadata when their source recording contains
GoPro GPMF or Insta360 metadata. This applies to both one-pass and
configure-only calibration. The selected calibration pair keeps its EXIF when
published to the game directory as `left.png` and `right.png`.

The stills of a pair a Hugin attempt is given are tagged: the pair that ends
up published, and the pair of any earlier attempt that was turned down. With a
selected-frame plan or match inspection every still is tagged before it is
retained or published. Any
other still stays untagged. A frame that came through an image reader is then
never a file (`docs/calibration-wall-time.md`); a still a writer made, as for
an end-relative sample, stays in the scratch directory without EXIF and is
deleted with it. Calibration used to tag every sampled still.

A solve that matched its frames from memory encodes and tags the pair an
attempt is given while that attempt runs, on other threads, and the attempt
starts with two stand-ins for them ([Stand-ins](#stand-ins)). The stills are
complete, with their EXIF, before anything opens one. Nothing opens the
stills of an attempt that the optimizer turns down on its stand-ins: they are
written and tagged all the same, and the solve waits for them before its next
attempt. A still that a writer
made, and the stills a plan or an inspection keeps, are files before the first
attempt and are tagged before it reads them, as before.

A plain solve reports this work under its optimizer stage. That stage reports
`started` with "Saving the camera frames and capture metadata the panorama
optimizer reads" before a pair is encoded and tagged, and `started` again,
with a message that begins "Preparing", when the Hugin project is made. The
failure report (`stitching/CalibrationFailure`, which the desktop and the
browser show) names the stage that last reported `started`. So a still that
cannot be written there, for a game directory that fills up or loses write
access during the solve, is shown as
"Failed stage: Run panorama optimizer (autooptimiser)" with the cause "Unable
to write image to file". Where every still is written before matching, with a
plan, a match inspection or a writer-made set, the same failure is shown under
the stage that reported before matching: "Find the ice rink and orient
cameras" in a calibration that starts from its input, as it was for every
still before. Neither label names the stills: a stage of their own needs a
label in both interfaces.

Available fields include camera make/model/serial, firmware, lens identity,
focal length/aperture, exposure time, ISO, exposure compensation, white balance,
sharpness, GPS position/altitude/speed/course and capture time. Fields are written only
when the recording supplies a supported value. Lens focal length is not guessed
from a field-of-view setting; gyro readings and other vendor data without an EXIF
counterpart are not copied into unrelated tags.

Each decoded frame carries its physical chapter URI and original presentation
timestamp through conversion and muxing. Consequently chapter changes, initial
seeks and camera synchronization do not reset the timestamp used to select
metadata. GPMF packets are selected by their interval, and exposure/ISO arrays
and GPS fixes within each packet are sampled at the frame's time. Insta360
exposure timestamps use the first-frame clock origin and clock units from its
protobuf metadata. Insta360 GPS timestamps are aligned to the chapter's
QuickTime UTC creation time; each fix covers at most one second, ending earlier
if the next fix arrives. Missing or invalid UTC origins skip these GPS records.
Unknown clocks and telemetry gaps do not inherit stale values. Capture time
uses the same chapter UTC origin plus the frame's original presentation timestamp.

ExifTool 13.50 is downloaded with a pinned SHA-256 by Bazel. Debian packages
(including Jetson and the Windows WSL installer) carry that same runtime under
`share/exiftool` and depend on `perl`. This avoids depending on the older
ExifTool versions supplied by Ubuntu 22.04/24.04. No separate ExifTool install is
needed for a Bazel build; Perl must be available on PATH.

A frame's metadata comes from one of two readers. A frame of a GoPro chapter
is read from the chapter's own metadata track, without ExifTool:
`CalibrationFrameExifWriter` asks `frame_exif::ReadGoproRangeMetadata` (below)
for that one frame, which takes milliseconds, and keeps the frame's tags under
its chapter and time. They answer for that frame and for no other. A chapter
that reader does not take (another camera, a remuxed file, a layout it was not
compared on) is read whole by ExifTool, once per chapter per calibration
operation and two chapters at a time, with a 90-second subprocess timeout and
a 64 MiB extracted-metadata limit. Only EXIF-related tags and timing are
retained, and what was read serves every still of that chapter. Once a chapter
has gone to ExifTool, its other frames are not asked of the native reader.

ExifTool's read walks the chapter's telemetry from end to end in Perl on one
core. For an 11 GB chapter whose pages are in the cache it takes 7 to 10 s,
and 9 to 13 s beside a solve. For a chapter that has not been read recently it
waits for the data: eight such chapters, three at a time on a busy host, took
9.8 to 108.5 s, and the last of them would have run into the 90-second limit,
which leaves the chapter's stills untagged. The native read of a frame takes
under a millisecond when the file's pages are cached, 0.3 to 1.0 ms in the
solve timed in `docs/calibration-wall-time.md`, and 6 to 17 ms when they are
not: 6 to 12 ms on the reader alone after the pages were dropped, 15 and 17 ms
for the first read of each chapter from a new process on a busy host.

The native reader's answer for a frame is what ExifTool's read gives for it,
tag for tag and character for character, so a still's bytes do not depend on
which reader tagged it. The two differ only where ExifTool gives nothing: it
stops for a whole chapter on a fault in any sample, and at 90 seconds, where
the native reader looks only at the samples the frame can fall into (see
below) and tags the still. Every error status of the native reader sends the
chapter to ExifTool, as a decline does. No status fails the tagging by itself:
an error says nothing of what ExifTool would give, and ExifTool's read of the
same file is what tagged the frame before the reader existed. Asking it keeps
the tags where it can read what the reader could not, and gives its own
failure, with the warning below, where it cannot. A range that is not one
cannot reach the reader: the writer has already refused such a frame.

A decline is in the reader's timing record. An error is not the reader's
answer, and it turns milliseconds into ExifTool's seconds for the chapter, so
the writer says it on stderr, once for the chapter however many of its frames
are tagged:

```
Camera metadata of GX010106.MP4 could not be read from the chapter's own track (Cannot read camera metadata from /games/tv-14-2/GX010106.MP4: the file ended early); ExifTool reads the chapter instead
```

The text in parentheses is the reader's message. The line gives no status
code on purpose. The failure report takes a line that holds a code and a
colon (`DATA_LOSS:`) for the cause of a calibration that fails later without
a cause of its own, and the desktop log paints a line as an error when it
holds `error`, `failed`, `failure` or most of the codes' names as a word, in
either case. The line's own words hold none of them, and its "could not"
puts it with the log's warnings. The reader's message can hold one: the
system's reason for a read that stopped can be "Input/output error", and
that line is painted as an error.
`frame_exif::NativeReadFailureNotice` builds it, and `calibration_failure_test`
holds it to the first of the two.

`HSTREAM_FRAME_EXIF_READER=exiftool` in the process environment leaves every
chapter to ExifTool. It is for the tests that compare the two readers and for
finding which of them a difference comes from; it is not a setting, nothing
saves it, and no configuration names it.

When the frames come from at most two chapters, one of each camera,
`CalibrationFrameExifWriter::ReadAhead` reads them on another thread from when
calibration starts: the frames from their chapters, and with ExifTool a
chapter that needs it, so that such a read runs beside everything that
precedes the first tagged still, which waits for it. Frames from more
chapters, as end-relative samples are, are read ahead only when every still is
tagged. Otherwise a still's two frames are read when it is tagged, so a solve
whose chapters go to ExifTool reads those of the pair it publishes and not,
two at a time, those of every sample. Frames whose timestamp is known only
once a writer has decoded them (end-relative stills) decide this after their
writers. A frame that was read ahead under another time than its still's is
read again when the still is tagged.

PNG writing changes metadata chunks without decoding or recompressing the
pixels, and adds no GPU readback. The write passes `-fast`: without it ExifTool
checks the CRC of every PNG chunk in Perl, 5 seconds for an 8K still against
0.25 for the tool run by hand and 0.4 to 1.0 inside calibration. The file it
writes is the same byte for byte, for a still written by OpenCV and for one
written by FFmpeg: the original with one `eXIf` chunk ahead of its image
data. `calibration_frame_exif_test` holds that for two PNGs laid out like
those stills: the file the writer makes has to be the one the pinned ExifTool
makes from the same arguments (`frame_exif::StillWriteArguments`) without
`-fast`. A published still from OpenCV is `IHDR`, `eXIf`, its `IDAT` chunks
(10754 of them in one 8K still) and `IEND`; one from FFmpeg has `pHYs`,
`cICP`, `cHRM` and `gAMA` ahead of `eXIf`. The test's PNGs have three `IDAT`
chunks, without and with those four. The two rewrites are not the same for
every PNG. Given a text chunk after the image data, ExifTool 13.50 moves it
ahead of the image data, and with `-fast` it also leaves the original where it
was; a chunk with a wrong CRC it refuses without `-fast` and copies with it.
Neither is something these writers produce. The EXIF is in place before
anything reads it: `pto_gen` reads it from the still or from its stand-in, and
the review dialogs fingerprint the still in the staging directory, which is
complete by then.

Live sources and ordinary videos without recognized camera metadata are
unchanged. Missing or malformed metadata logs a warning and leaves the
calibration PNG usable; cancellation still cancels calibration, and stops a
read that is still running. So does leaving calibration for any other reason.
A chapter whose turn comes after either gets no ExifTool process.

The reads are stopped, and their processes gone, before calibration removes
its scratch directory. ExifTool starts with every descriptor its parent has
open at that moment, among them a still that another thread is encoding or
decoding, and keeps it until it exits. NFS cannot remove a directory around a
file that a process holds. With the stills removed first, a solve that failed
while such a read was running left its scratch directory behind: the still
became a `.nfs` file until ExifTool was stopped, and nothing removed the
emptied `hstream-calibration-input-*` directory afterwards.

`calibration_frame_exif_test` covers the writer: both readers, a still tagged
from a GoPro chapter with and without `HSTREAM_FRAME_EXIF_READER=exiftool`
that has to come out the same byte for byte, a frame read ahead that is not
read again, a frame that was not read ahead and gets its own tags, a write
that waits for the read started ahead of it instead of starting another, the
`-fast` rewrite against the full one, and the stderr line for a chapter the
native reader cannot read: once for the chapter, and none for a chapter the
reader declines or was not asked for.
`calibration_stills_test` covers calibration's use of it: with a chapter that
carries camera metadata, each still, or the stand-in an attempt is handed for
it, has the EXIF of its own frame when Hugin reads it, in the reader and the
writer path, and so has every still a plan retains or an inspection publishes.
With GoPro chapters a solve starts no ExifTool read, and hands Hugin the files
the ExifTool path hands it. It also
holds the order above, with a script in perl's place that never finishes and
reports whether the scratch directory was still there when it was stopped,
and that a cancellation ends a solve that waits for such a read. Both tests
write their chapters themselves, so neither needs ffmpeg or footage:
`TestCameraChapter.h` has the boxes of one second of video and an Insta360
trailer, which ExifTool has to read, and `TestGoproChapter.h` the GoPro
recordings that `gopro_frame_metadata_test` compares the two readers on. They
need perl, which runs ExifTool: without it the first fails, and the second
says in its last line that no EXIF was checked. Run as root, the second cannot
make a still unwritable and says that as well.

Run the metadata and transport tests with:

```sh
bazelisk test --config=opt --cpu=k8 \
  //src/libs/stitching:calibration_frame_exif_test \
  //src/libs/stitching:calibration_stills_test \
  //src/libs/common:decoded_frame_sequence_meta_test \
  //src/libs/common:decoded_frame_sequence_meta_validation_test \
  //src/libs/common:decoded_frame_sequence_meta_dso_test \
  //src/libs/stitching:gopro_frame_metadata_test
```

For a real-recording smoke check, first create a disposable PNG, then run:

```sh
bazel-bin/src/libs/stitching/calibration_frame_exif_test \
  /path/to/source.MP4 /path/to/disposable.png 10.5
exiftool -config '' -a -G1 -s -n -EXIF:all /path/to/disposable.png
```

The last argument is the original timestamp in seconds within that physical
source file, not the synchronized pipeline timestamp.

## Stand-ins

`pto_gen` takes the two stills as files, and uses little of them. Traced
with `strace` on two 8K stills of 88 and 85 MB (Hugin 2025.0.1, Exiv2
0.28.8), it reads the first 8191 bytes of each through libpng, which stops at
the first image data, and then walks the file's chunks through Exiv2 for the
EXIF, with one read at each chunk header. What it uses of a read is the eight
bytes that name the chunk. On local disk the reads are 4096 bytes, 10,780 of
them for the larger still, and half of the file passes through its buffer
that way. On the NFS home they are 8192 bytes, 10,769 of them, which is all
of the file. Inside calibration, over the pair on the NFS home, it took 0.02
to 0.04 s in 19 of 23 runs of the build before stand-ins and 0.12 to 0.13 s
in the other four; on local disk 0.02 s. Over two stand-ins it takes 0.02 to
0.08 s on the NFS home and 0.01 s on local disk. What the stand-ins save is
the wait for the encoders and ExifTool ahead of it, not time in `pto_gen`
(`docs/calibration-wall-time.md`). What it writes into `hm_project.pto` of a
still is its width and height, the exposure value (`Eev`) and the crop factor
from its EXIF, and its name. `autooptimiser` opens the two files as well and
walks them the same way; its project is the same with the stills beside it,
with stand-ins, and without any file, when it also prints two `Exiv2: Error
reading metadata` lines. `pano_modify` and `pano_trafo` open no image.

A stand-in is therefore a PNG with the still's header and its EXIF and no
pixels: the signature, the `IHDR` chunk that `cv::imwrite` gives the still
(the frame's width and height, 8 or 16 bits, RGB or RGB with alpha, no
interlace), one `IDAT` chunk holding an empty zlib stream, because libpng
wants image data to follow the header, and `IEND`. `write_still_stand_in` in
`ConfigureStitching.cpp` writes those 65 bytes, and the ExifTool run that tags
a still tags it: the same arguments give the same `eXIf` chunk, 420 bytes for
a frame of the reference game, in 0.18 s where the 88 MB still takes 0.37 s.
For that pair `pto_gen` writes the same project, byte for byte, from the two
stand-ins of 497 bytes and from the two stills.

A solve from memory makes the two stand-ins of the pair an attempt is given
in its scratch directory, as `<still>.stand-in.png`, while two threads encode
the stills, and tags them before a third thread tags the stills.
`HuginProject::Configure` then gets the frames, the stand-ins and a function
that waits for the stills (`Options::image_pixels`, `image_stand_ins`,
`await_images`). It copies the stand-ins into its staging directory as
`left.png` and `right.png`, runs `pto_gen`, the optimizer and the projection
on them, and renders from the frames. Before the first reader of a still it
waits for the stills and puts them in the stand-ins' place: before a leveling
or a crop prompt is announced, before `nona` (when it was asked for, when the
renderer declined or failed, and for Auto Crop's preview), before an OpenCV
mapping backend decodes them, before a renderer that was not handed both
frames decodes them, and in any case before the provenance, the validators and
publication. That is the point where it runs `pto_gen` again, on the stills,
and compares the project with the one the stand-ins gave:

- The same bytes: the attempt goes on. This is the only case seen with the
  installed tools.
- Another project, or `pto_gen` failed on the stand-ins in the first place:
  the attempt is given up, one line on stderr says `Stand-ins for the camera
  images did not serve (...); starting again from the images themselves`, and
  `Configure` runs once more from the complete stills, as it did before there
  were stand-ins. Nothing of the first pass is kept, its report that the
  alignment succeeded included, so a second pass whose alignment is turned
  down still lets the solve try another pair. A still that ExifTool could not
  tag when its stand-in was ends here too, with the warning below and the
  untagged still published, as before.
- A still that could not be encoded ends the solve with the encoder's
  failure, whatever the attempt made of the stand-ins meanwhile, and nothing
  is published. An exception out of an encoder or the tagger is such a
  failure, `Unable to write the camera stills: ...`. Either way the solve
  hears of it only once both encoders are over.

A still is published with the modification time of its stand-in. The check
that a calibration's files are in order reads a still newer than
`hm_project.pto` as one that was replaced after the project was made from it,
and here the project is made first: from the stand-in, which is what
`pto_gen` reads of the still. Only a file's owner may set its time. On a
mount where the process writes files it does not own in the kernel's eyes
the time cannot be set, and the pass is given up like one whose project
differs: the pass from the stills makes its project after them and dates
nothing.

### Written once

A captured still is a file in the solve's scratch directory, which the solve
removes when it returns, and `Configure` used to copy the pair into its
staging directory: 173 MB for the reference game, 0.37 s on the NFS home. It
now puts each still there as a second name of the scratch file
(`Options::images_are_scratch`, a hard link), so publication renames the
bytes the encoder wrote. A symbolic link would not do in the hard link's
place: `pto_gen` writes the path of a linked image's target into its project
where it writes a file's own name (Hugin 2025.0.1 and 2023.0.0 both), so the
project would not be the one the still gives.

The scratch name does not wait for the scratch directory. `Configure` removes
it when the attempt is about to publish: after the last check of the staged
files, before the generation's identity is prepared and before the first
rename, with the stitch lock held. The still then has one name, and the
rename that publishes it is the last thing that changes it. Nothing changes a
published file once the transaction that published it has released the stitch
lock, in its bytes, its link count or its change time. A process that waited
for that lock finds the stills as they stay: a stitcher load of a game on
NFS, which pins both stills and compares their change times before it is
done, the rink-map revision, which reads both under the same comparison, the
desktop's signature of the map's files. No record made at publication holds
a still's change time or link count. The generation identity binds the
projects, the maps, the seam and the provenance by file number, size and both
times, and of the two stills only the game's inventory has anything, their
size. A scratch directory that a stopped process left behind shares no file
with a published generation either. Until that point the scratch names stay:
a pass that is given up starts again from them, and so does a later attempt
of the same pair. An attempt that fails after it ends the solve, so nothing
asks for them again.

On NFS a name that some process still holds open is renamed, not removed,
and its file keeps both names until that process lets go. Nothing should
hold a still's scratch name at that point of a solve: its encoder has closed
it, and the ExifTool and Hugin processes that were started while it was open
have ended. A solve of GoPro chapters on the NFS home had both stills at one
link when it released the lock (`docs/calibration-wall-time.md`). So had a
solve of the same game with its two chapters left to ExifTool
(`HSTREAM_FRAME_EXIF_READER=exiftool`), which reads them ahead: the two reads
took 9.7 s each and ended 7.3 s after the stills were encoded, the attempt
then started on its stand-ins, and a second process that had queued on the
stitch lock for 3.9 s got it with both stills at one link and saw no change in
the two seconds after. The thirteen files it published are the native
reader's byte for byte. Chapters that are read when a still is tagged, as the
frames of more than two chapters are, were not run on NFS.

Where the file system makes no hard link the still is copied as before, and
so is every retained input, from a selected-frame bundle or a match set:
those files belong to their bundles and must not come to share a file with a
generation. The `frame-stage` record says which it was: `detail=linked` when
both stills were, `copied`, or `stand-ins` for the two small files an attempt
starts with. `frame-await` beside it is how long an attempt waited for its
stills when it came to need them.

Where no stand-in can be written (a frame of another kind than a reader
returns, a scratch directory that takes no file), the attempt waits for the
stills before it begins. The renderer is handed the frames a reader is to
return, 8-bit BGR or BGRA and 16-bit BGR. The matcher also takes 16-bit
frames with alpha; a still of those is decoded for the render, as every still
was. `Configure` waits for the stills before every return that publishes
nothing, one that precedes its staging directory included (an attempt
cancelled as it begins, one that a check of its options turns down), so no
encoder or tagger is at work when it has returned. Such an attempt reports
how it ended. The solve then asks for the stills' own status, which is its
failure if they could not be written, so a later attempt of the same pair
reads them as files and a later pair finds no encoder at work: one pair's
stills are on their way at a time, which keeps the frames in memory within
the bound.

`calibration_stills_test` holds this with scripted tools: an ExifTool that
does not tag a still until the attempt's panorama is being written, so that
the project has to be made and rendered before the stills are tagged, and
publication still gets the files' own generation; every reader, which has to
find the complete stills (a `nona` that was asked for the maps, one that
takes over from a renderer that declined, one that renders Auto Crop's
preview, an OpenCV mapping backend, and the two prompts); the three ways a
stand-in does not serve; a still that cannot be encoded; an encoder that
throws, where the solve must not hear of it, nor the attempt's staging
directory go, before the other still is written; a solve that goes on
to another pair; an attempt that is turned down while its stills are being
tagged, whose staging directory has to outlive the taggers; 16-bit frames
with alpha; a plan carried to publication from its captured frames, whose
render decodes nothing, and from its retained bundle, whose stills keep
their one name; a reader that queues on the stitch lock while an attempt
publishes, and from the moment it gets the lock has to find each still with
one name and the change time it keeps; and a cancellation at each point.
OpenCV's encoder throws for no frame the matcher takes, so for the encoder
that throws the test binary defines `cv::imwrite` itself: the dynamic linker
hands that definition to calibration's encoders, and it passes every image
on to OpenCV's except the stills of that one case.
Where `hugin-tools` is installed it also asks the four real tools a solve
runs while its images are stand-ins: a solve with the real `pto_gen` must not
start again, for 16-bit frames and for 8-bit frames with alpha;
`autooptimiser` must give one answer with the stand-ins and with the stills,
in the `-a` mode a solve runs for a game without per-camera optics whose lens
fit is automatic and in the `-p` mode it runs for any other; and so must
`pano_modify`, given the arguments a solve gives it for the game's projection
and framing, and `pano_trafo`, asked as the renderer asks it about the
project `pano_modify` wrote. Nothing compares those two at run time, so a
later version of either that read an image would otherwise go unnoticed.
Without the tools it prints `SKIP:` and names in its last line the ones that
were not asked. `hugin_project_test` hands
`Configure` stand-ins without frames: the renderer then has to wait for the
stills and show their pixels, not the stand-ins'. Handed the wait without
stand-ins, it has to wait before it asks `pto_gen`, and cancelled as it
begins it has to wait before it returns. It also holds how an image is
staged: as the scratch file itself, at once or in a stand-in's place, whose
scratch name is gone and whose published name is final when `Configure`
reports the canvas complete, with the stitch lock still held; a copy of any
other image; and a copy of a scratch file on another file system than the
game, which stays the caller's. In `calibration_stills_test` the dialog of a
prompt finds both stills under the scratch stills' own file numbers.

### Nothing decodes a still before it is published

A solve from memory that renders in process and shows no prompt publishes
its two stills without anything having decoded them. The encoder writes a
still, ExifTool rewrites it with `-fast`, which copies each chunk without
checking its CRC, `pto_gen` walks its chunk headers, and the checks of the
staged files read its header for the size. The generation's identity binds
the projects, the maps, the seam and the provenance, and neither still. So a
still whose bytes are damaged between its encode and its publication is
published, the solve reports success, and the first thing that decodes the
still finds the damage: the leveling or the crop dialog, a reframe after a
saved edit, the rink-map editor, or a render with `nona`.

Before the renderer took the frames, it decoded both stills from their files.
A damaged still made it decline, `nona` then failed on the same file, and the
solve ended with an error. That decode was not there to check the stills, and
it is gone for the solves that hand the frames over. A solve that announces a
leveling or a crop prompt, renders with `nona`, crops automatically or maps
with an OpenCV backend still has both stills decoded before it publishes.

## Native GoPro reader

`frame_exif::ReadGoproRangeMetadata(video, first_seconds, last_seconds)` in
`GoproFrameMetadata.*` reads a GoPro chapter's camera fields, and the telemetry
of the frames from `first_seconds` to `last_seconds`, without ExifTool.
`CalibrationFrameExifWriter` calls it for each frame it tags, with that frame's
time as both ends of the range, and goes to ExifTool for the chapter when it
returns nothing or an error.

Its result is a `GoproRangeMetadata`, on purpose not the `Metadata` the writer
keeps one of per chapter. ExifTool's `Metadata` covers its whole chapter; this
covers one range. For a frame time in the range, its `ForFrame` gives the same
map as `frame_exif::ForFrame` of what ExifTool gives for the whole file: the
same tags with the same characters. For any other frame it gives nothing, and
it hands out no `Metadata`, so a result does not fit the writer's per-chapter
cache, where it would tag a frame outside the range with the camera fields
alone. The two parts a `Metadata` is made of, the camera fields and the
samples of the range, are private: `gopro_frame_metadata_test` reaches them
through a friend type it defines, to compare them with ExifTool's, and no
other caller can build a `Metadata` from a range. A writer that keeps a result
reads again when `ForFrame` gives nothing. A read for one frame takes
milliseconds, so the simple use is one read per frame, which is what the
writer does: it keeps the frame's tags and nothing else of the result. A range
of minutes reads every packet in it.

The reader itself is `ReadGoproFrameDocument` in `GoproFrameDocument.*`. It
writes the part of ExifTool's JSON that `Parse` reads, with the keys ExifTool
gives a camera's file and the same printed numbers, and
`ReadGoproRangeMetadata` passes that to `Parse`, so there is still one mapping
from telemetry to EXIF. It is a library of its own, `:gopro_frame_document`,
below `:calibration_frame_exif`. The writer can therefore call the reader
without a dependency cycle, and the reader's arithmetic alone is compiled with
`-ffp-contract=off`: Perl multiplies and adds in two operations, and a fused
multiply-add gives a GPS time another millisecond for some day and second
scales.

It reads the top-level atom headers, the `moov` atom once (0.1 to 3.6 MiB), the
last 40 bytes of the file, and the `gpmd` samples a frame in the range can
fall into: one sample of 2 to 170 KiB for one frame, two when the frame is
within 10 us of a packet boundary. A HERO11 with GPS on also needs the first
sample of the track, see below. On an 11 GB chapter on NFS a read for one frame
takes 6 to 12 ms when the file's pages are not in the client's cache and 0.5 to
0.8 ms when they are, most of it the open and the close; without an NFS
delegation for the file those two cost about 1.4 ms each. The ExifTool read of
the same chapter takes 7 to 10 s when its pages are cached. Chapters that had
not been read recently took it a median of 40 s, three at a time on a busy
host.

Each call that reaches the file prints
`HSTREAM_TIMING scope=calibration step=frame-exif-native` with the file name,
followed by `left to ExifTool: <reason>` when the reader declines the file.
A file that cannot be opened, or is not a regular file, prints no record and
gives `NotFound` with the system's reason at the end of its message. The
writer's stderr line above carries that message, as it does for every other
error status.

### What it takes, and the fallback rule

The reader returns nothing (`nullopt`) for a file it declines, and the caller
then uses ExifTool. An error status is not a decline: the reader has no answer,
and but for an invalid range that says nothing of what ExifTool would give, so
a writer that is not to tag less than today asks ExifTool then as well. The
test for declining is the file's layout, not a list of models: ExifTool decodes
GPMF by record type, so a layout gives the same output whichever camera wrote
it. The reader declines what it parses and finds outside this list:

- Top level: `ftyp` with the brand `mp41` first, and after it one `moov`, at
  least one `mdat` and empty `free` atoms, in any order, with nothing after the
  last atom, a 64-bit size on `mdat` only, and an end that does not read as an
  Insta360, LigoGPS or MIE trailer. ExifTool reads other atoms and trailers for
  tags of the same names, and treats other brands differently.
- `moov`: one `mvhd` (version 0, no flags), one `udta`, `iods` and tracks, in
  any order. In `udta`: one `GPMF`, `FIRM` and `LENS` at most once each, plus
  `CAME`, `SETT`, `MUID`, `HMMT`, `BCID`, `GUMI`, `©xyz` and `free`, which give
  no requested tag.
- Tracks: one HEVC (`hvc1`) video track whose one sample description holds the
  picture's fields and the decoder configuration `hvcC`, and no other atom;
  sound and time code tracks; and one `meta` track of `gpmd` samples with the
  sample description the cameras write.
  A track holds `tkhd`, `tref`, `edts` and one `mdia`, which holds `mdhd`
  (version 0, no flags), `hdlr` and `minf` in that order. `minf` holds `vmhd`,
  `smhd`, `gmhd`, `dinf` and one `stbl`, which holds one `stsd` with one entry
  and the tables `stts`, `stsc`, `stsz`, `stco` or `co64`, `stss`. The GPMF
  track's tables have to agree with each other: ExifTool reads tables that do
  not in ways of its own. The video track lists its sample sizes one by one:
  ExifTool expands one size and a count into a list of any length.
- Camera settings in `udta/GPMF`: `MINF`, `CASN`, `FMWR`, `PTEV`, `PTSH`,
  `PTWB` as one string each and `VFPS` as two 32-bit integers, each at most
  once. `VFPS` must be there.
- Telemetry in a `gpmd` sample: `SHUT` as floats, `ISOE` as 16-bit integers,
  `GPS9` with the structure `lllllllSS` and nine 32-bit scales, `GPS5` with
  five, `GPSF`, `GPSP` and `GPSU`. A GPS stream has to be the last record of
  its container, because that is the only record ExifTool scales.
- Every scale (`SCAL`) the reader comes to, in the camera settings and in the
  samples it reads, whatever the stream: stored as a number, and not zero.
  ExifTool divides the values of a container's last record by the container's
  scales when it has a tag for that record, and stops with an error when one it
  divides by is zero. The reader does not work out which ones those are, so it
  also declines files that ExifTool reads: those with a zero ExifTool does not
  divide by, or with a scale stored as the text of a number.
- Text is printable ASCII without `"` and `\`, not empty, and not `true` or
  `false` in any case: ExifTool's JSON escapes or rewrites anything else.
- GPS times from 1970 through 2099, and sizes within the limits below.

So a file goes to ExifTool when it is H.264, has an `fdsc` or other metadata
track, was remuxed (ffmpeg writes another brand and other atoms), is truncated,
carries a Karma `GLPI` stream, or stores one of these values in another type.
That includes GoPro models whose files are not laid out like this; none was
available to compare.

The reader does not parse everything, and what it does not parse it takes as
it is:

- `iods`, and `tkhd`, `tref`, `edts`, `vmhd`, `smhd`, `gmhd` and `dinf`, are
  accepted by name and never opened, like the `udta` atoms above that give no
  requested tag. ExifTool 13.50 has no requested tag in any of them.
- Of the atoms it opens it reads no more than the list above needs. Of the
  sound and time code tracks that leaves out the sample descriptions after the
  format code, of the video track's the fields of the picture and the contents
  of `hvcC`, and of all three the sample tables but for whether the video
  track's `stsz` gives one size. ExifTool takes a `VideoFrameRate` from the
  video track's `stts`; `Parse` prefers the one from GPMF, which is why `VFPS`
  must be there.
- Other GPMF records are passed over, whatever their type: besides the
  settings and telemetry above, the reader acts on `TYPE`, `SCAL`, `GLPI` and
  the containers `DEVC` and `STRM` only. ExifTool 13.50 has a tag for 122
  keys. Fifteen of them give a requested tag: the seven settings and the seven
  telemetry records above, and `GLPI`.
- The order of the atoms in `moov` and after `ftyp`, how many `mdat`, `free`
  and unopened atoms there are, and the version and flags of the GPMF track's
  sample tables are not checked.

So a file can differ from the compared recordings in these and still be taken.
One such difference changed what ExifTool prints, and is declined now. With a
`JPEG` atom in the video track's sample description, ExifTool makes a document
for each video sample too, with its time and duration, and numbers the GPMF
documents after them: the keys of the reader's document and the samples of
its result were then not ExifTool's, though the tags of every frame and range
compared on two such recordings were. The reader now takes a video sample
description only when `hvcC` is its one atom, as in all 594 camera files it
takes under the recordings directory. A survey of the 1169 camera files there
gives the same 594 taken, with the same tags for the frame at 0.5 s, before
and after that rule.

Three of these rules are ExifTool's own, restated: which `gpmd` samples it
hands to a dashcam's decoder, which file endings it takes for a trailer, and
how it turns GPS9 days and seconds into a time. The comment at the top of
`GoproFrameDocument.cpp` names where each comes from in ExifTool 13.50; they
have to be read again there when the pin moves.

Only what is read is checked. ExifTool reads every sample, and stops for the
whole file when it divides by a zero scale in any of them; today that leaves
the stills of the chapter without EXIF. The reader reads the samples a frame
in the range can fall into, none of which has no duration, and the first
sample of the track when one of those repeats a tag (see below), whatever
that sample's duration. A zero scale in a sample it does not read changes
nothing: the reader gives what ExifTool gives for the same recording without
the fault. The unit test pins two such cases, a sample of no duration and a
sample outside the range. A zero scale in a sample it does read declines the
read, also when that sample is the track's first and the frame lies in
another.

A HERO11 with GPS on writes every fix twice, as `GPS5` and as `GPS9`, so a
packet's document holds `GPSLatitude`, `GPSDateTime` and others more than once.
ExifTool's JSON keeps the first one found, except in the one document where the
tag was first found in the whole file, where it keeps the last. The reader
looks for that document in the first sample of the track: when a packet in the
range repeats a tag, it reads the first sample too, and it declines the file if
the tag is not in that sample's own document, because finding it would mean
reading every sample before the range.

### Limits

All are declined, not errors. Whatever the range: 32 MiB of `moov`, above
which ExifTool skips the atom, 4 MiB per sample, 2^20 samples in the track,
16 top-level atoms, 64 atoms in any other container, four levels of GPMF
nesting, 16384 tags in a GPMF block and 256 bytes in a string. Atom, table and
record sizes are checked against their containers before use.

What one call may read and print follows the range it asks for, not what the
file says:

| | For one frame | For each second of the range | At most |
| --- | ---: | ---: | ---: |
| Samples within a second of the range | 64 | 16 more | 2^20 |
| Bytes of the samples a frame in the range can fall into | 8 MiB | 1 MiB more | 64 MiB |
| Text of one GPMF block, and of the JSON handed to `Parse` | 256 KiB | 64 KiB more | 16 MiB |

The cameras write one sample a second, of 2 to 170 KiB, and ExifTool prints
0.9 to 4.0 kB for one, so a frame needs two samples and 8 kB at most. The
first sample of the track, when no frame of the range can fall into it and it
is read because a tag repeats, is not counted in the second row: it may be
4 MiB like any sample, and its text may fill a block's allowance. The ceilings
are for a whole chapter. One compared chapter, 48 minutes long, holds 88.7 MiB
of samples: a read of that whole chapter is declined, and its frames and
ranges are read.

This is what bounds a hostile file. A 10 MB file made with 20000 samples
inside the 10 us around one frame took a read of that frame 0.58 to 0.75 s and
270 to 280 MB of memory before these allowances; the read is now declined in
under 0.2 ms. The costliest one-frame read still accepted, of those tried
(60 samples around the frame, a document just under 256 KiB), takes 5 to 9 ms
and under 10 MB.

### How it was checked

`gopro_frame_metadata_test` builds small recordings laid out like the cameras'
(`TestGoproChapter.h`) and runs the pinned ExifTool on each with the arguments
the writer uses: `frame_exif::ChapterReadArguments` builds them for both. The
two must agree on every sample of the chapter, on every frame read alone at
both sides of each packet and GPS fix edge, and on twelve ranges between such
frames, which must also give nothing for a frame just outside them. This
covers what the available recordings do not: GPS5 alone, a first packet
without GPS, empty and zero-length packets, records without a value, several
samples in a chunk, `moov` before `mdat`, values at the ends of their ranges,
GPS scales that do not divide (among them fixes whose time is only right
without a fused multiply-add), and six randomly filled recordings. It also
checks that 105 other layouts and limits are declined, each for its own reason,
and that 1500 damaged copies of a recording are read or declined without a
read error; under AddressSanitizer and UBSan that run is clean. Of the reader's
85 reasons, 77 are each expected by a case, as are the seven places it names
an unexpected atom in; the other eight guard conversions and bounds that the
checks before them already ensure. Three of the declined recordings have a
scale the reader refuses, and ExifTool is asked about those too: it has to stop
on the two with a zero it divides by, and to read the one whose scale is the
text of a number. The test needs `perl` on PATH. It takes about 20 to 25 s on
a desktop, 70 to 90 s on the Jetson and four minutes under the sanitizers. A
busy desktop has taken 67 s and a busy Jetson 163 s, so its Bazel timeout is
`long`.

The same binary compares real chapters and runs the longer checks:

```sh
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --compare /path/to/GX010106.MP4 \
  --reference /tmp/GX010106.json --full 0 0.5 1.000999 1.001 270.5
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --time /path/to/GX010106.MP4 270.5 5 --evict
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --random 200 1
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --damaged 400 1
```

`--compare` prints both tag maps for each time and exits 1 on a difference, 3
when the reader leaves the file to ExifTool. `--full` also compares every
sample of the chapter, then reads frames at packet and fix edges one at a
time, 20000 of them unless `--probes` says otherwise, and then 30 ranges of
0.05 to 120 s. `--reference` keeps ExifTool's output between runs, since
ExifTool takes from 3 s to more than a minute for a chapter. `--random N SEED`
compares N randomly filled recordings. `--damaged N SEED` changes a few bytes
at one place in N recordings and compares those the reader still takes: it
looks for a way to change ExifTool's answer, or to stop ExifTool, that the
reader does not notice. It found the rules on header flags, the sample
description, zero scales and video sample sizes. Both exit 1 on a difference
and 4 when ExifTool stopped on a recording the reader took: that is a fault in
a sample the reader had no reason to read, or a hole in what it checks, and
has to be looked at.

Compared this way on 2026-12-12, with no difference: 76 chapters, the fourteen
of one game and one from each of 62 other directories of recordings. Each was
compared at 20 frame times (its first and last second, frames next to packet
boundaries and a spread between), on every sample (636717 in all), on 4000
single-frame reads and on 30 ranges. They are HERO11 Black with firmware
H22.01.02.12.00 (1 chapter), H22.01.02.30.00 (6) and H22.01.02.32.00 (22):
15 with GPS off, 12 with GPS on and no fix, 2 with a fix, at 29.97 fps and one
at 59.94 fps; and MISSION 1 PRO with firmware H26.01.02.02.70 (47), 10 of them
with a fix, at 59.94 fps. The whole of the 48-minute chapter was left to
ExifTool, as said under Limits; its frames and ranges agree. A read of the
frame at 0.5 s takes 594 of the 1169 camera files under the recordings
directory and declines 572 for their file type (remuxed files and other
cameras) and 3 that are truncated. Of 1000 randomly filled recordings 986 were
compared, on 1331899 frames, and 14 declined. Of 3000 damaged ones the reader
still took 2121, which agreed on 4586265 frames, and declined 879. ExifTool
read every recording the reader took.

Those comparisons were made before the reader looked at the video sample
description. With that rule in, the fourteen chapters of the one game were
compared again the same way, without a difference: 20 frame times, every
sample, 4000 single-frame reads and 30 ranges each. A read of the frame at
0.5 s took the same 594 of the 1169 camera files and gave the same tags.
`--random 200 51` compared 198 recordings on 274726 frames and `--damaged 500
11` the 350 the reader still took on 750865 frames, without a difference and
without a recording that ExifTool stopped on.

The same day, 34 further recordings were built with fixtures that are not kept
in the test, most of them to vary what the reader does not check: other orders
of `moov`'s children and of the GPS streams, several exposure, ISO and GPS
streams in a packet, telemetry outside a stream, several `mdat` atoms, a second
`tkhd` and an edit list in the GPMF track, flags on its sample tables, other
atoms in the video sample description. The reader took all 34 and agreed with
ExifTool on 40312 single-frame reads. The samples of one differed, the
recording with the `JPEG` atom described above; the reader declines it now, as
it does the others that put another atom into the video sample description.
