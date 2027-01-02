// A libavcodec that has no decoder, as far as a program asks which decoders there are. That is how the
// Jetson's libavcodec answers for the codecs of an archive, whose decoders there all decode on hardware; here
// no codec is answered at all. Two tests put it before libavcodec's own answer on a host whose libavcodec does
// decode: the stills library's test links it into a second program of its cases, and the stills tool test
// preloads it, as a shared library, into the program that reads pictures, which then refuses by name before it
// reads anything of a game, once its command line and the baseline are read.
#include <stddef.h>

const void* av_codec_iterate(void** place) {
  (void)place;
  return NULL;
}
