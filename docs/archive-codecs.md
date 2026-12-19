# Archive encoding policy

New mobile Program archives use H.264 High, 8-bit 4:2:0 on NVIDIA and AMD.
The route's ceiling, bitrate and keyframe interval come from
`video_out.program_mobile`, and a configuration that sets them keeps its own
values; the baseline ships 3840x2160 at 24 Mbit/s. At that size the stream is
High profile at Level 5.2 and 59.94 fps, and the frame rate is what a device
refuses first: phone decoders that manage 4K60 in HEVC commonly cap H.264 at
4K30, so this no longer plays everywhere the 1080p copy did. A smaller ceiling
widens the set of devices that take it. Old saved HEVC
codec/profile settings cannot change this route's format. Other desktop
archives retain their existing HEVC settings.

The web service sets `video_out.prefer_h264: true` in each private runtime
configuration after saved controls. NVIDIA archive admission queries the selected
GPU's H.264 dimensions and macroblock budget. Program outputs use
H.264 only when their resolved geometry fits without resizing. Stitched panoramas
always use HEVC, retaining their resolved 8-bit or Main10 profile. The 4K route
already promises a UHD bound. Oversized or unresolved one-pass canvases retain
HEVC; an unavailable GPU capability query fails admission rather than assuming a
limit. This preference does not alter network or preview codecs.

The native web highlight adapter sets `HighlightReelPipeline::Request::prefer_h264`.
It tests the actual full output geometry against the same selected GPU limits,
converts eligible exports to 8-bit, and retains HEVC for larger frames. Native Qt
highlight exports retain their source-following codec and bit depth. Both paths
retain AAC audio and the existing publication, remux and cleanup ownership.

No existing recording is rewritten. Download names, variant choices and byte-range
playback remain unchanged. HEVC outputs still require browser HEVC support.
