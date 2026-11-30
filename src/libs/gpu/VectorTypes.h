#pragma once

// CUDA's vector types, `uchar4` and its like, for host code on either backend.
// CUDA's runtime API header brings them with it. HIP's does not, and Runtime.h
// keeps HIP's full runtime header out of host code. A header that names one of
// these types in what host code sees includes this one.
#include "hstream/src/libs/gpu/Runtime.h"

#if defined(HSTREAM_USE_HIP) && !defined(__HIPCC__)
#pragma push_macro("__noinline__")
#include <hip/hip_vector_types.h>
#pragma pop_macro("__noinline__")
#endif
