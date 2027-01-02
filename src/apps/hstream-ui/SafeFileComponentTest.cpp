// One rule cleans a text into a part of a file's name, and it is written twice: `safeFileComponent` of the
// Highlights export, which is Qt and local to its dialog, and `hm::shifts::FileComponent`, which names a
// player's shift video without Qt. This test compiles the dialog's own function, taken out of its source by
// the build, and holds both to one table of answers.
#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace {
#include "src/apps/hstream-ui/SafeFileComponent.inc"
} // namespace

int main() {
  const std::vector<std::pair<std::string, std::string>> cases = {
#include "hstream/src/libs/shifts/testdata/file_component_cases.inc"
  };
  bool ok = cases.size() >= 20;
  if (!ok)
    std::cerr << "FAIL: the table of names holds " << cases.size() << " cases\n";
  for (const auto& [text, name] : cases) {
    const std::string dialog =
        safeFileComponent(QString::fromUtf8(text.data(), static_cast<int>(text.size()))).toStdString();
    const std::string library = hm::shifts::FileComponent(text);
    if (dialog != name || library != name) {
      std::cerr << "FAIL: the name of [" << text << "] must be [" << name << "]: the dialog gives [" << dialog
                << "] and the library [" << library << "]\n";
      ok = false;
    }
  }
  if (ok)
    std::cout << "safe_file_component_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
