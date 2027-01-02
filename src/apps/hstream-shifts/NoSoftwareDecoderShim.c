// Preloaded by the stills tool test into the program that reads pictures: a libavcodec that has no decoder,
// as far as the program asks which decoders there are. That is how the Jetson's libavcodec answers for the
// codecs of an archive, whose decoders there all decode on hardware; here no codec is answered at all. The
// program then refuses by name before it opens anything, on a host whose libavcodec does decode.
#include <stddef.h>

const void* av_codec_iterate(void** place) {
  (void)place;
  return NULL;
}
