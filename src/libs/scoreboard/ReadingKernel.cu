#include "hstream/src/libs/scoreboard/ReadingCell.h"
#include "hstream/src/libs/scoreboard/ReadingKernel.h"

namespace hm::scoreboard {
namespace {
constexpr int kThreads = 128;
constexpr int kWidth = 32, kHeight = 48, kPixels = kWidth * kHeight;
struct Strokes {
  int digit;
  float gap;
};
struct Scratch {
  uchar4 rgb[kPixels];
  float light[kPixels];
  int hist[3][256];
  float holes[96], middle[2];
  int dark_pixels;
  float floor[3], weights[3], levels[7];
  Strokes primary;
  float candidates[10];
};
__device__ int bound(int x, int extent) {
  return min(max(x, 0), extent - 1);
}
__device__ float brightness(uchar4 p) {
  return (p.x * p.x + p.y * p.y + p.z * p.z) / (3.f * 255.f);
}
__device__ int rounded(float f) {
  return int(floorf(f + .5f));
}
__device__ int blend(int a, int b, int c, int d, float dx, float dy) {
  return rounded((a + (b - a) * dx) * (1 - dy) + (c + (d - c) * dx) * dy);
}
__device__ uchar4 interpolate(uchar4 a, uchar4 b, uchar4 c, uchar4 d, float dx, float dy) {
  return make_uchar4(
      blend(a.x, b.x, c.x, d.x, dx, dy), blend(a.y, b.y, c.y, d.y, dx, dy), blend(a.z, b.z, c.z, d.z, dx, dy), 255);
}
__device__ uchar4 pixel(const uchar4* board, int w, int h, float x, float y) {
  const int ix = int(floorf(x)), iy = int(floorf(y));
  const auto* a = board + bound(iy, h) * w;
  const auto* b = board + bound(iy + 1, h) * w;
  return interpolate(a[bound(ix, w)], a[bound(ix + 1, w)], b[bound(ix, w)], b[bound(ix + 1, w)], x - ix, y - iy);
}
// Match the two image operations used in calibration: translate the cell on
// the board first, then resize that integer-pixel cell with replicated edges.
__device__ uchar4 normalized(const uchar4* board, int w, int h, ReadingCell r, int x, int y, float dx, float dy) {
  const float u = fminf(r.w - 1.f, fmaxf(0.f, (x + .5f) * r.w / kWidth - .5f));
  const float v = fminf(r.h - 1.f, fmaxf(0.f, (y + .5f) * r.h / kHeight - .5f));
  const int ix = int(u), iy = int(v);
  const float left = r.x + dx * r.w, top = r.y + dy * r.h;
  const float x0 = left + ix, x1 = left + min(ix + 1, r.w - 1), y0 = top + iy, y1 = top + min(iy + 1, r.h - 1);
  return interpolate(
      pixel(board, w, h, x0, y0),
      pixel(board, w, h, x1, y0),
      pixel(board, w, h, x0, y1),
      pixel(board, w, h, x1, y1),
      u - ix,
      v - iy);
}
__device__ void clear_hist(Scratch& s) {
  __syncthreads();
  for (int i = threadIdx.x; i < 3 * 256; i += blockDim.x)
    s.hist[i / 256][i % 256] = 0;
  __syncthreads();
}
__device__ void add_rgb(Scratch& s, uchar4 p) {
  atomicAdd(&s.hist[0][p.x], 1);
  atomicAdd(&s.hist[1][p.y], 1);
  atomicAdd(&s.hist[2][p.z], 1);
}
__device__ float percentile(const int* hist, int count, float fraction) {
  const float rank = (count - 1) * fraction;
  const int lower = int(rank), upper = int(ceilf(rank));
  int total = 0, first = -1;
  for (int i = 0; i < 256; ++i) {
    total += hist[i];
    if (total > lower && first < 0)
      first = i;
    if (total > upper)
      return first + (i - first) * (rank - lower);
  }
  return 255;
}
// Seven narrow windows avoid the segment joints. Use the strongest smoothed
// cross-section of a bar, since the source need not be perfectly centered.
__device__ float segment(const float* light, int index) {
  constexpr int windows[7][4] = {
      {10, 0, 22, 10},
      {19, 11, 32, 18},
      {19, 30, 32, 38},
      {10, 38, 22, 48},
      {0, 30, 13, 38},
      {0, 11, 13, 18},
      {10, 18, 22, 30}};
  const int* r = windows[index];
  bool horizontal = index == 0 || index == 3 || index == 6;
  int count = horizontal ? r[3] - r[1] : r[2] - r[0], length = horizontal ? r[2] - r[0] : r[3] - r[1];
  float best = -1000, older = 0, previous = 0;
  for (int i = 0; i < count; ++i) {
    float sum = 0;
    for (int j = 0; j < length; ++j)
      sum += light[(r[1] + (horizontal ? i : j)) * kWidth + r[0] + (horizontal ? j : i)];
    if (i >= 2)
      best = fmaxf(best, .25f * (older + 2 * previous + sum) / length);
    older = previous;
    previous = sum;
  }
  return best;
}
// Whether a cell's dead segments leave this one out.
__device__ bool dead_segment(int dead, int index) {
  return (dead >> index) & 1;
}
// A cell's dead segments take no part: not in the peak, not in the two tests that separate lit strokes from
// unlit ones, not in the comparison with the numerals. Numerals that the working segments show alike are one
// class, and the digit returned is the lowest of them: with no dead segment, the numeral itself.
__device__ Strokes classify(const float* levels, bool dark, int dead) {
  float peak = -1000;
  for (int i = 0; i < 7; ++i)
    if (!dead_segment(dead, i))
      peak = fmaxf(peak, levels[i]);
  if (peak < 14)
    return {dark ? kBlank : kUnreadable, 0};
  int mask = 0;
  float weakest = 1, strongest = 0;
  for (int i = 0; i < 7; ++i) {
    if (dead_segment(dead, i))
      continue;
    const float strength = levels[i] / peak;
    if (strength >= .50f) {
      mask |= (1 << i);
      weakest = fminf(weakest, strength);
    } else
      strongest = fmaxf(strongest, strength);
  }
  if (strongest <= .44f && weakest - strongest >= .22f)
    for (int i = 0; i < 10; ++i)
      if (mask == (Glyph(i) & ~dead))
        return {i, weakest - strongest};
  return {kUnreadable, 0};
}
__device__ bool edge_glow(const uchar4* board, int w, ReadingCell r) {
  if (r.x + 1.2f * r.w >= w)
    return false;
  for (int band = 0; band < 2; ++band) {
    float start = band == 0 ? .20f : .62f;
    int first = r.y + int(r.h * start), end = r.y + max(int(r.h * start) + 1, int(r.h * (start + .16f)));
    int left = r.x + int(r.w * .50f), right = r.x + int(r.w * 1.20f);
    int interior = max(1, int(r.w * .46f));
    const auto column = [&](int x) {
      float value = 0;
      for (int y = first; y < end; ++y)
        value += brightness(board[y * w + x]);
      return value / (end - first);
    };
    float peak = 0;
    for (int x = left; x < left + interior; ++x) {
      const float value = column(x);
      peak = fmaxf(peak, value);
      if (peak - value > 8)
        return false;
    }
    if (column(right) < peak + 12)
      return false;
  }
  return true;
}
__device__ void classify_dot(const uchar4* board, int width, int height, ReadingCell cell, Scratch& s, int8_t* output) {
  int first = max(0, cell.y - cell.h), last = min(height, cell.y + 2 * cell.h);
  int count = (last - first) * cell.w;
  clear_hist(s);
  for (int i = threadIdx.x; i < count; i += blockDim.x)
    add_rgb(s, board[(first + i / cell.w) * width + cell.x + i % cell.w]);
  __syncthreads();
  if (threadIdx.x < 3)
    s.floor[threadIdx.x] = percentile(s.hist[threadIdx.x], count, .2f);
  clear_hist(s);
  for (int i = threadIdx.x; i < cell.w * cell.h; i += blockDim.x) {
    auto p = board[(cell.y + i / cell.w) * width + cell.x + i % cell.w];
    float v = fmaxf(p.x - s.floor[0], fmaxf(p.y - s.floor[1], p.z - s.floor[2]));
    atomicAdd(&s.hist[0][max(0, rounded(v))], 1);
  }
  __syncthreads();
  if (threadIdx.x == 0)
    *output = percentile(s.hist[0], cell.w * cell.h, .65f) >= 28;
}
constexpr int kNoAnchor = -999999;

__device__ bool inside(ReadingCell cell, int dx, int dy, int w, int h) {
  return cell.x + dx >= 0 && cell.y + dy >= 0 && cell.x + dx + cell.w <= w && cell.y + dy + cell.h <= h;
}
__device__ int lamp_light(const uchar4* board, int w, int h, int x, int y) {
  const uchar4 p = board[bound(y, h) * w + bound(x, w)];
  return (p.x * p.x + p.y * p.y + p.z * p.z + 382) / 765;
}
__device__ int smoothed_lamp(const uchar4* board, int w, int h, int x, int y, int sx, int sy) {
  constexpr int weights[] = {1, 4, 6, 4, 1};
  int sum = 0;
  for (int j = -2; j <= 2; ++j)
    for (int i = -2; i <= 2; ++i)
      sum += weights[j + 2] * weights[i + 2] * lamp_light(board, w, h, x + i * sx, y + j * sy);
  return (sum + 128) / 256;
}
__device__ int lamp_contrast(const uchar4* board, int w, int h, ReadingCell dot, int dx, int dy) {
  const int x = dot.x + (dot.w - 1) / 2 + dx, y = dot.y + (dot.h - 1) / 2 + dy;
  const int sx = max(1, (dot.w + 2) / 5), sy = max(1, (dot.h + 2) / 5);
  const auto sample = [&](int u, int v) { return smoothed_lamp(board, w, h, u, v, sx, sy); };
  return 4 * sample(x, y) - sample(x - dot.w, y) - sample(x + dot.w, y) - sample(x, y - dot.h) - sample(x, y + dot.h);
}
__device__ bool has_stroke(const uchar4* board, int w, int h, ReadingCell blank, int dx, int dy) {
  const auto grid = [&](int x, int y) {
    return lamp_light(
        board, w, h, blank.x + dx + ((blank.w - 1) * x + 8) / 16, blank.y + dy + ((blank.h - 1) * y + 8) / 16);
  };
  const int ceiling = (grid(8, 5) + grid(8, 11)) / 2 + 32;
  return grid(8, 2) > ceiling || grid(3, 5) > ceiling || grid(13, 5) > ceiling || grid(8, 8) > ceiling ||
      grid(3, 11) > ceiling || grid(13, 11) > ceiling || grid(8, 14) > ceiling;
}
// A colon anchors where both of its lamps are on the board and lit.
__device__ int colon_score(const uchar4* board, int w, int h, ReadingCell upper, ReadingCell lower, int dx, int dy) {
  if (!inside(upper, dx, dy, w, h) || !inside(lower, dx, dy, w, h))
    return kNoAnchor;
  const int first = lamp_contrast(board, w, h, upper, dx, dy);
  if (first < 48)
    return kNoAnchor;
  const int second = lamp_contrast(board, w, h, lower, dx, dy);
  return second >= 48 ? 5 * (first + second) + 2 * min(first, second) : kNoAnchor;
}
__global__ void registration_scores(
    const uchar4* board,
    int w,
    int h,
    const ReadingCell* cells,
    ClockRegistration anchors,
    int* scores) {
  const int index = blockIdx.x * blockDim.x + threadIdx.x, side = 2 * anchors.radius + 1;
  if (index >= side * side)
    return;
  const int dx = index % side - anchors.radius, dy = index / side - anchors.radius;
  int best = kNoAnchor;
  for (int i = 0; i < anchors.count; ++i) {
    const auto& format = anchors.formats[i];
    const auto upper = cells[format.dots[0]];
    if (format.dot_count == 2) {
      best = max(best, colon_score(board, w, h, upper, cells[format.dots[1]], dx, dy));
      continue;
    }
    if (!inside(upper, dx, dy, w, h))
      continue;
    const int first = lamp_contrast(board, w, h, upper, dx, dy);
    if (first < 48)
      continue;
    bool blank = true;
    for (int j = 0; j < format.blank_count && blank; ++j) {
      const auto spare = cells[format.blanks[j]];
      blank = inside(spare, dx, dy, w, h) && !has_stroke(board, w, h, spare, dx, dy);
    }
    if (blank)
      best = max(best, 9 * first);
  }
  scores[index] = best;
}
// Every thread uses the same total order: strength, distance from nominal,
// then row and column.
__device__ int strongest(const int* scores, int radius, int* indices) {
  const int lane = threadIdx.x, side = 2 * radius + 1;
  const auto rank = [&](int i) {
    const int dx = i % side - radius, dy = i / side - radius;
    return scores[i] * 2049LL - dx * dx - dy * dy;
  };
  const auto better = [&](int a, int b) {
    if (a < 0)
      return b;
    if (b < 0)
      return a;
    const auto ar = rank(a), br = rank(b);
    return ar == br ? min(a, b) : ar > br ? a : b;
  };
  int best = -1;
  for (int i = lane; i < side * side; i += kThreads)
    best = better(best, i);
  indices[lane] = best;
  __syncthreads();
  for (int stride = kThreads / 2; stride; stride >>= 1) {
    if (lane < stride)
      indices[lane] = better(indices[lane], indices[lane + stride]);
    __syncthreads();
  }
  return indices[0];
}
// Repeated punctuation must have a distinct winning peak.
__global__ void choose_registration(const int* scores, int radius, int* offset, int* found) {
  __shared__ int indices[kThreads];
  const int lane = threadIdx.x, side = 2 * radius + 1;
  const int peak = strongest(scores, radius, indices), x = peak % side, y = peak / side;
  int runner = kNoAnchor;
  for (int i = lane; i < side * side; i += kThreads)
    if (max(abs(i % side - x), abs(i / side - y)) >= 7)
      runner = max(runner, scores[i]);
  __syncthreads();
  indices[lane] = runner;
  __syncthreads();
  for (int stride = kThreads / 2; stride; stride >>= 1) {
    if (lane < stride)
      indices[lane] = max(indices[lane], indices[lane + stride]);
    __syncthreads();
  }
  if (lane == 0) {
    const bool accept = scores[peak] > 0 && (scores[peak] - indices[0]) * 8 >= scores[peak];
    offset[0] = accept ? x - radius : 0;
    offset[1] = accept ? y - radius : 0;
    *found = accept;
  }
}
// A corner picked a few pixels off moves the small digits at the edge of the
// board out of their cells. One block for each field with a colon of its own
// finds that colon near the game clock's offset, by the game clock's colon
// score and order and without its runner-up test. With a dark colon every
// score is equal and the nearest translation, none, wins.
constexpr int kLocalRadius = 8, kLocalSide = 2 * kLocalRadius + 1;
__global__ void local_registration(
    const uchar4* board,
    int w,
    int h,
    const ReadingCell* cells,
    ClockRegistration anchors,
    int* offsets,
    int* found) {
  __shared__ int scores[kLocalSide * kLocalSide];
  __shared__ int indices[kThreads];
  // Without a game clock lamp to register on, the search is around the saved cells.
  const int gx = anchors.count ? offsets[0] : 0, gy = anchors.count ? offsets[1] : 0;
  const auto upper = cells[anchors.locals[blockIdx.x][0]], lower = cells[anchors.locals[blockIdx.x][1]];
  for (int i = threadIdx.x; i < kLocalSide * kLocalSide; i += kThreads)
    scores[i] =
        colon_score(board, w, h, upper, lower, gx + i % kLocalSide - kLocalRadius, gy + i / kLocalSide - kLocalRadius);
  __syncthreads();
  const int peak = strongest(scores, kLocalRadius, indices);
  if (threadIdx.x == 0) {
    offsets[2 * blockIdx.x + 2] = gx + peak % kLocalSide - kLocalRadius;
    offsets[2 * blockIdx.x + 3] = gy + peak / kLocalSide - kLocalRadius;
    if (!anchors.count && blockIdx.x == 0)
      offsets[0] = offsets[1] = *found = 0;
  }
}

// Moves a cell with its anchor to where it is read. False when that takes it
// off the board.
__device__ bool placed(ReadingCell& cell, const int* offsets, int w, int h) {
  if (offsets) {
    const int* offset = offsets + 2 * cell.anchor;
    if (!inside(cell, offset[0], offset[1], w, h))
      return false;
    cell.x += offset[0];
    cell.y += offset[1];
  }
  return true;
}
// A digit cell's strength, for the decode to compare with its neighbours: how
// bright the strongest working segment of its centre sample is, before the
// holes' median is taken off.
__device__ uint8_t cell_strength(const float* levels, int dead) {
  float peak = 0;
  for (int i = 0; i < 7; ++i)
    if (!dead_segment(dead, i))
      peak = fmaxf(peak, levels[i]);
  return min(255, rounded(peak));
}
// The strengths of a board of red LEDs in the camera's light, from the pixels
// as they are. Its digits are read by their red light alone, and
// classify_kernel measures their strengths in that light. A white reflection
// takes most of a lit segment's red light and adds to the camera's, so neither
// strength compares a cell under one with a clear cell: the decode takes both.
__global__ void strength_kernel(
    const uchar4* board,
    int w,
    int h,
    const ReadingCell* cells,
    const int* offsets,
    uint8_t* seen) {
  __shared__ float light[kPixels];
  __shared__ float levels[7];
  auto cell = cells[blockIdx.x];
  const bool on_board = placed(cell, offsets, w, h);
  if (!on_board || cell.dot) {
    if (threadIdx.x == 0)
      seen[blockIdx.x] = on_board ? 0 : kOffBoard;
    return;
  }
  for (int i = threadIdx.x; i < kPixels; i += blockDim.x)
    light[i] = brightness(normalized(board, w, h, cell, i % kWidth, i / kWidth, 0, 0));
  __syncthreads();
  if (threadIdx.x < 7)
    levels[threadIdx.x] = segment(light, threadIdx.x);
  __syncthreads();
  if (threadIdx.x == 0)
    seen[blockIdx.x] = cell_strength(levels, cell.dead);
}
// A cell's strength in the light it is read by, and in the camera's where that
// is the same light.
__device__ void put_strength(uint8_t* strength, uint8_t* seen, int cell, uint8_t value) {
  strength[cell] = value;
  if (seen)
    seen[cell] = value;
}
// `seen` is null when strength_kernel has measured the camera's light already.
__global__ void classify_kernel(
    const uchar4* board,
    int w,
    int h,
    const ReadingCell* cells,
    const int* offsets,
    int8_t* output,
    uint8_t* strength,
    uint8_t* seen) {
  __shared__ Scratch s;
  auto cell = cells[blockIdx.x];
  const bool on_board = placed(cell, offsets, w, h);
  if (threadIdx.x == 0)
    put_strength(strength, seen, blockIdx.x, on_board ? 0 : kOffBoard);
  if (!on_board) {
    if (threadIdx.x == 0)
      output[blockIdx.x] = kUnreadable;
    return;
  }
  if (cell.dot) {
    classify_dot(board, w, h, cell, s, output + blockIdx.x);
    return;
  }
  if (threadIdx.x < 10)
    s.candidates[threadIdx.x] = -1;
  for (int sample = 0; sample < 5; ++sample) {
    const float dx = sample == 1 ? -.09f : sample == 2 ? .09f : 0.f;
    const float dy = sample == 3 ? -.05f : sample == 4 ? .05f : 0.f;
    clear_hist(s);
    for (int i = threadIdx.x; i < kPixels; i += blockDim.x) {
      int x = i % kWidth, y = i / kWidth;
      auto p = normalized(board, w, h, cell, x, y, dx, dy);
      s.rgb[i] = p;
      s.light[i] = brightness(p);
      if (x >= 13 && x < 19 && ((y >= 10 && y < 18) || (y >= 30 && y < 38))) {
        add_rgb(s, p);
        s.holes[6 * (y < 18 ? y - 10 : y - 22) + x - 13] = s.light[i];
      }
    }
    __syncthreads();
    // The centre sample's segments before the holes' median is taken off:
    // the cell's strength.
    if (sample == 0 && threadIdx.x < 7)
      s.levels[threadIdx.x] = segment(s.light, threadIdx.x);
    if (threadIdx.x < 3)
      s.floor[threadIdx.x] = percentile(s.hist[threadIdx.x], 96, .5f);
    // Retain the sub-code brightness of the dark gaps. Rounding it to an
    // 8-bit bin can turn a blank leading score cell into an unknown.
    if (threadIdx.x < 96) {
      const float value = s.holes[threadIdx.x];
      int rank = 0;
      for (int j = 0; j < 96; ++j)
        rank += s.holes[j] < value || (s.holes[j] == value && unsigned(j) < threadIdx.x);
      if (rank == 47 || rank == 48)
        s.middle[rank - 47] = value;
    }
    if (threadIdx.x == 0)
      s.dark_pixels = 0;
    clear_hist(s);
    if (sample == 0 && threadIdx.x == 0)
      put_strength(strength, seen, blockIdx.x, cell_strength(s.levels, cell.dead));
    for (int i = threadIdx.x; i < kPixels; i += blockDim.x) {
      add_rgb(s, s.rgb[i]);
      s.light[i] -= (s.middle[0] + s.middle[1]) * .5f;
      if (s.light[i] < 14)
        atomicAdd(&s.dark_pixels, 1);
    }
    __syncthreads();
    if (threadIdx.x < 7)
      s.levels[threadIdx.x] = segment(s.light, threadIdx.x);
    __syncthreads();
    if (threadIdx.x == 0)
      s.primary = classify(s.levels, s.dark_pixels >= int(ceilf(.94f * (kPixels - 1))) + 1, cell.dead);
    __syncthreads();
    if (s.primary.digit >= 0 && fmaxf(s.floor[0], fmaxf(s.floor[1], s.floor[2])) > 215) {
      if (threadIdx.x < 3)
        s.weights[threadIdx.x] = fmaxf(0.f, percentile(s.hist[threadIdx.x], kPixels, .94f) - s.floor[threadIdx.x]);
      __syncthreads();
      float sum = fmaxf(1, s.weights[0] + s.weights[1] + s.weights[2]);
      for (int i = threadIdx.x; i < kPixels; i += blockDim.x) {
        auto p = s.rgb[i];
        s.light[i] = ((p.x - s.floor[0]) * s.weights[0] + (p.y - s.floor[1]) * s.weights[1] +
                      (p.z - s.floor[2]) * s.weights[2]) /
            sum;
      }
      __syncthreads();
      if (threadIdx.x < 7)
        s.levels[threadIdx.x] = segment(s.light, threadIdx.x);
      __syncthreads();
      if (threadIdx.x == 0) {
        auto color = classify(s.levels, false, cell.dead);
        if (color.digit != s.primary.digit)
          s.primary = {kUnreadable, 0};
        else
          s.primary.gap = fminf(s.primary.gap, color.gap);
      }
    }
    __syncthreads();
    if (sample == 0 && s.primary.digit == kBlank) {
      if (threadIdx.x == 0)
        output[blockIdx.x] = kBlank;
      return;
    }
    if (threadIdx.x == 0 && s.primary.digit >= 0) {
      auto& best = s.candidates[s.primary.digit];
      best = fmaxf(best, s.primary.gap);
    }
  }
  if (threadIdx.x == 0) {
    float first = -1, second = -1;
    int digit = kUnreadable;
    for (int i = 0; i < 10; ++i) {
      const float score = s.candidates[i];
      if (score > first) {
        second = first;
        first = score;
        digit = i;
      } else
        second = fmaxf(second, score);
    }
    if (first - second < .16f)
      digit = kUnreadable;
    // A neighbour's glow lights the two strokes of a 1. The class that holds 1 shows those strokes and no
    // other, whatever else it holds, so the glow is taken for any of it.
    if (digit >= 0 && ((NumeralClass(digit, cell.dead) >> 1) & 1) && edge_glow(board, w, cell))
      digit = kBlank;
    output[blockIdx.x] = digit;
  }
}
// Applied only on sampled frames of a board calibrated for red LEDs.
__global__ void isolate_red(uchar4* board, int count) {
  const int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < count) {
    const auto rgb = board[i];
    const int excess = max(0, int(rgb.x) - max(int(rgb.y), int(rgb.z)));
    const int red = min(int(rgb.x), 4 * excess);
    board[i] = make_uchar4(red, red, red, 255);
  }
}
} // namespace
cudaError_t ClassifyCells(
    uchar4* board,
    bool red_only,
    int width,
    int height,
    const ReadingCell* cells,
    int count,
    const ClockRegistration& registration,
    int* registration_scratch,
    int8_t* result,
    uint8_t* strength,
    cudaStream_t stream) {
  const int n = RegistrationScores(registration);
  int* offsets = RegistrationScratch(registration) ? registration_scratch + n : nullptr;
  int* found = offsets ? registration_scratch + RegistrationFound(registration) : nullptr;
  if (registration.count) {
    registration_scores<<<(n + kThreads - 1) / kThreads, kThreads, 0, stream>>>(
        board, width, height, cells, registration, registration_scratch);
    auto status = cudaGetLastError();
    if (status != cudaSuccess)
      return status;
    choose_registration<<<1, kThreads, 0, stream>>>(registration_scratch, registration.radius, offsets, found);
    status = cudaGetLastError();
    if (status != cudaSuccess)
      return status;
  }
  // Like the game clock's lamps, a field's own are found before the red isolation.
  if (registration.local_count) {
    local_registration<<<registration.local_count, kThreads, 0, stream>>>(
        board, width, height, cells, registration, offsets, found);
    const auto status = cudaGetLastError();
    if (status != cudaSuccess)
      return status;
  }
  // Each cell's strength in the camera's light follows its strength in the light it is read by.
  uint8_t* seen = strength + count;
  if (red_only) {
    // The camera's light is the board as it is, before only its red light is kept.
    strength_kernel<<<count, kThreads, 0, stream>>>(board, width, height, cells, offsets, seen);
    auto status = cudaGetLastError();
    if (status != cudaSuccess)
      return status;
    const int pixels = width * height;
    isolate_red<<<(pixels + 255) / 256, 256, 0, stream>>>(board, pixels);
    status = cudaGetLastError();
    if (status != cudaSuccess)
      return status;
  }
  classify_kernel<<<count, kThreads, 0, stream>>>(
      board, width, height, cells, offsets, result, strength, red_only ? nullptr : seen);
  return cudaGetLastError();
}
} // namespace hm::scoreboard
