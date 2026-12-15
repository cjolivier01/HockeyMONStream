#include "src/apps/hstream-ui/ElapsedText.h"

#include <iostream>
#include <utility>

// The browser prints these same texts from `stream-elapsed.js`; its test holds
// the same table.
int main() {
  const std::pair<qint64, const char*> cases[] = {
      {0, "0.0 s"},
      {49, "0.0 s"},
      {50, "0.1 s"},
      {7249, "7.2 s"},
      {7250, "7.3 s"},
      {59949, "59.9 s"},
      {59950, "1m 00s"},
      {60499, "1m 00s"},
      {60500, "1m 01s"},
      {188620, "3m 09s"},
      {3599499, "59m 59s"},
      {3599500, "1h 00m"},
      {3749999, "1h 02m"},
      {3750000, "1h 03m"},
      {90000000, "25h 00m"},
      {-1, ""},
  };
  bool passed = true;
  for (const auto& [milliseconds, expected] : cases) {
    const auto actual = hm::ui::elapsed_text(milliseconds);
    if (actual != QString::fromLatin1(expected)) {
      std::cerr << milliseconds << " ms printed \"" << actual.toStdString() << "\", expected \"" << expected << "\"\n";
      passed = false;
    }
  }
  return passed ? 0 : 1;
}
