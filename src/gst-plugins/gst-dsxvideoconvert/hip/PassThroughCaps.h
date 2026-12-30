// Which caps the HIP converter has nothing to do for.
//
// The converter writes fields of its own into every output caps: its source template names
// `interlace-mode=progressive`, and the element adds `block-linear`, the memory type and the device from
// its settings. A stage before it that fixes its caps with the converter's answer in hand names all of
// them, and the two sides are equal. A stage that fixes its caps by itself names the memory type and the
// device and neither of the other two: the play tracker does so for every caps it says after its first,
// once its size is known, as when the stitcher before it has sized its canvas and says its caps again.
// Such caps are the same picture, and a converter that took them for a conversion would refuse a picture
// it only has to hand on.
#ifndef GST_DSX_VIDEO_CONVERT_HIP_PASS_THROUGH_CAPS_H_
#define GST_DSX_VIDEO_CONVERT_HIP_PASS_THROUGH_CAPS_H_

#include <gst/gst.h>

// Whether `input` and `output` say one picture: they are equal, or they are fixed and equal once `input`
// names the two fields it may leave out, each with what a picture's caps mean without it:
// `interlace-mode=progressive` and `block-linear=false`. Anything else is a conversion: another size,
// format, colorimetry or rate, a field on one side alone, either of the two fields with another value,
// and caps that name no memory type or no device, which do not say that the picture is where the output
// says it is.
bool dsx_hip_same_picture(const GstCaps* input, const GstCaps* output);

// What the element reads the caps of a packed input as: `output`, where the two differ and say one
// picture, so that the element finds them equal; `input` for everything else, equal caps among it. Neither
// is taken: what is returned is one of the two that were given.
GstCaps* dsx_hip_read_as(GstCaps* input, GstCaps* output);

#endif // GST_DSX_VIDEO_CONVERT_HIP_PASS_THROUGH_CAPS_H_
