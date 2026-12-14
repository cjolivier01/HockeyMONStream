#pragma once

namespace hm::benchmark {
// hstream-cli --benchmark-decode GAME_ID [--frames=N | --seconds=N] [--warmup=N]
// DecodeTiming.h has the options and what a camera's result counts.
int Decode(int argc, char** argv);
} // namespace hm::benchmark
