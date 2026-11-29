#pragma once

// For tests that need raw frames turned into surfaces in front of an element
// under test. Returns the factory name of an element that takes video/x-raw
// RGBA and produces video/x-raw(memory:NVMM) in the format downstream asks
// for: the SDK's converter on NVIDIA, and a test-only element on AMD, which
// has no raw-input converter. The AMD element uploads RGBA; for other formats
// it allocates a surface of the right layout and leaves its pixels unset.
const char* test_surface_upload();
