#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {
bool ends_with(const std::string& value, const std::string& suffix) {
  return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string trimmed(const std::string& line) {
  const auto first = line.find_first_not_of(" \t\r\n");
  return first == std::string::npos ? std::string() : line.substr(first, line.find_last_not_of(" \t\r\n") - first + 1);
}

// hmscoreboardobserve is the native scoreboard observer's GStreamer element,
// so a use of the token that begins that name is the element's. Every other
// use is forbidden, including on a line that also names the element.
bool names_scoreboard_launcher(const std::string& line) {
  const std::string token = "hmscoreboard";
  const std::string element = "hmscoreboardobserve";
  size_t position = line.find(token);
  while (position != std::string::npos && line.compare(position, element.size(), element) == 0)
    position = line.find(token, position + 1);
  return position != std::string::npos;
}
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> forbidden = {
      "python3",
      "HM_PYTHON",
      "PYTHONPATH",
      "setup_pretrained_assets.py",
      "hmlib.cli",
      "hmorientation",
      "hmcreate_control_points",
      "hmfind_ice_rink",
      "hmscoreboard"};
  bool ok = argc > 1;
  bool audited_int8_launcher = false;
  bool ui_binary_python = false;
  bool audited_backend_module = false;
  bool ui_binary_backend_module = false;
  // Hold the hmscoreboard exemption to its cases before reading any file:
  // the launcher alone, the native element once and twice, and both on one
  // line in either order.
  if (!names_scoreboard_launcher("hmscoreboard --game-id x") || names_scoreboard_launcher("hmscoreboardobserve") ||
      !names_scoreboard_launcher("hmscoreboardobserve hmscoreboard --game-id x") ||
      !names_scoreboard_launcher("hmscoreboard --game-id x hmscoreboardobserve") ||
      names_scoreboard_launcher("hmscoreboardobserve hmscoreboardobserve")) {
    std::cerr << "FAIL: the hmscoreboard exemption does not tell the Python launcher from the native element\n";
    ok = false;
  }
  for (int i = 1; i < argc; ++i) {
    std::ifstream input(argv[i]);
    if (!input) {
      std::cerr << "FAIL: unable to inspect production runtime source " << argv[i] << '\n';
      ok = false;
      continue;
    }
    const std::string path = std::filesystem::path(argv[i]).lexically_normal().generic_string();
    char magic[4]{};
    input.read(magic, sizeof(magic));
    const bool elf = input.gcount() == 4 && std::string(magic, 4) == "\177ELF";
    input.clear();
    input.seekg(0);
    std::string line;
    size_t line_number = 0;
    while (std::getline(input, line)) {
      ++line_number;
      // The package builder contains a negative payload audit for these exact
      // strings. Keep that guard in scope without mistaking it for a launcher.
      if (line.find("grep -RIE") != std::string::npos)
        continue;
      for (const std::string& token : forbidden) {
        if (line.find(token) != std::string::npos) {
          if (token == "hmlib.cli") {
            // This is an identity check on the optional backend envelope, not
            // a Python launcher. Keep all other native runtime uses forbidden.
            if (ends_with(path, "src/apps/hstream-ui/HStreamWindow.cpp") &&
                trimmed(line) ==
                    "launch.value(\"module\").toString() != \"hmlib.cli.hmtrack\" || launch.value(\"game_id\").toString() != game ||") {
              audited_backend_module = true;
              continue;
            }
            if (elf && ends_with(path, "src/apps/hstream-ui/hstream-ui") &&
                line.find("hmlib.cli.hmtrack") != std::string::npos) {
              std::string remaining = line;
              for (size_t position; (position = remaining.find("hmlib.cli.hmtrack")) != std::string::npos;)
                remaining.erase(position, std::string("hmlib.cli.hmtrack").size());
              if (remaining.find(token) == std::string::npos) {
                ui_binary_backend_module = true;
                continue;
              }
            }
          }
          if (token == "python3") {
            // Explicit source-checkout INT8 preparation is offline. Audit the
            // one launcher exactly; every other UI source stays in scope.
            if (ends_with(path, "src/apps/hstream-ui/Int8PreparationDialog.cpp") &&
                trimmed(line) == "process_.setProgram(env.value(\"HSTREAM_INT8_PYTHON\", \"python3\"));") {
              audited_int8_launcher = true;
              continue;
            }
            // The UI binary embeds that launcher's default interpreter name.
            // Continue checking all native model/calibration launcher tokens.
            if (elf && ends_with(path, "src/apps/hstream-ui/hstream-ui")) {
              ui_binary_python = true;
              continue;
            }
            // These package dependencies support the offline InStat and scoreboard
            // tools shipped alongside native playback and calibration.
            if (ends_with(path, "scripts/make_deb.sh") &&
                (trimmed(line) == "python3," || trimmed(line) == "python3-pil, python3-numpy, python3-opencv," ||
                 trimmed(line) == "Suggests: python3-av"))
              continue;
          }
          if (token == "hmscoreboard" && !names_scoreboard_launcher(line))
            continue;
          std::cerr << "FAIL: production runtime source " << argv[i] << ':' << line_number
                    << " contains forbidden Python launcher token " << token << '\n';
          ok = false;
        }
      }
    }
  }
  if (ui_binary_python && !audited_int8_launcher) {
    std::cerr << "FAIL: UI interpreter literal requires the audited offline INT8 launcher source\n";
    ok = false;
  }
  if (ui_binary_backend_module && !audited_backend_module) {
    std::cerr << "FAIL: UI backend module literal requires the audited envelope identity check\n";
    ok = false;
  }
  return ok ? 0 : 1;
}
