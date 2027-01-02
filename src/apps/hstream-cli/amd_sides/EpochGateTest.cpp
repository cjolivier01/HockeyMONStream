// The gate an epoch's command waits at on AMD (EpochGate.h): which lines of the launch's input give the
// stitcher an epoch, form by form, as the application's handler reads them, and which give none; the gate,
// which hands on every other line, keeps an epoch's while the run says a frame has its mask still to read,
// hands it on when the run says none has, and at the run's deadline with its line; and the application's own
// text of what the recognizer and the gate were written against, read from PipelineApp.cpp and
// RuntimePropertyAllowlist.h: the three parsers, the list of live properties, the Pipeline tab's rule for a
// property it may set, the handler's order, and the poll that asks the seam for a byte at every tick. No
// graph and no GPU.
// docs/gpu-backend-one-application-plan.md, unit 30p.
#include <glib.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/EpochGate.h"

namespace {
using hm::application::amd::epoch::Answer;
using hm::application::amd::epoch::Gate;
using hm::application::amd::epoch::GivesTheStitcherAnEpoch;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// An epoch as the desktop writes one: the angle, the authorization, the corners.
const char kValue[] = "2:u315:0,0,0,0,0,0,0,0";

std::string Base64(const std::string& text) {
  gchar* encoded = g_base64_encode(reinterpret_cast<const guchar*>(text.data()), text.size());
  const std::string token = encoded;
  g_free(encoded);
  return token;
}

// The Pipeline tab's set of `property` to the epoch's value at the stitcher's place in the graph.
std::string Inspected(const std::string& property) {
  return "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " " + Base64(property) + " " +
      Base64(kValue) + "\n";
}

// The forms that give the stitcher an epoch.
void TestTheFormsThatGiveAnEpoch() {
  const std::string epoch = std::string("hmstitcher0 stitched-output-epoch=") + kValue;
  const std::pair<const char*, std::string> rows[] = {
      // The two forms that set the property today, as the desktop and a test write them.
      {"the single form", "@set-property " + epoch + "\n"},
      {"the group form with one assignment", "@set-properties " + epoch + "\n"},
      {"the group form, the epoch last, as the desktop writes it",
       "@set-properties dsplaytracker0 fixed-edge-rotation-angle-left=1.5;dsplaytracker0 "
       "fixed-edge-rotation-angle-right=1.5;" +
           epoch + "\n"},
      {"the group form, the epoch first", "@set-properties " + epoch + ";hmstitcher0 exposure=1\n"},
      {"the group form, the epoch between two",
       "@set-properties hmstitcher0 shadow-lift=2;" + epoch + ";hmstitcher0 exposure=1\n"},
      // The handler's own blanks: around the command, between the element and the property, around the
      // property and the value, around a group's assignments.
      {"blanks and tabs where the handler trims them",
       std::string("@ \t set-property \t hmstitcher0 \t  stitched-output-epoch \t= ") + kValue + " \t\n"},
      {"blanks around a group's assignments",
       "@set-properties\thmstitcher0 exposure=1 ;\t " + epoch + " ; hmstitcher0 shadow-lift=2\n"},
      {"a tab behind the command's word", "@set-property\t" + epoch + "\n"},
      // A command ends at a carriage return as at a line feed, and keys may stand before its `@`.
      {"a carriage return before the line's end", "@set-property " + epoch + "\r\n"},
      {"a key before the command", "h@set-property " + epoch + "\n"},
      {"a second command of the line, behind a carriage return", "@seek 1 2\r@set-properties " + epoch + "\n"},
      {"a line without its end", "@set-property " + epoch},
      // An epoch whose value is empty or odd is the stitcher's to refuse: the line still names the property.
      {"an empty value", "@set-property hmstitcher0 stitched-output-epoch=\n"},
      {"a value with a `=` in it", "@set-property hmstitcher0 stitched-output-epoch=a=b\n"},
      // More than sets it today: the spellings GObject finds the property by, which the application's list
      // of live properties refuses, and the Pipeline tab's form, which refuses a text property.
      {"an underscore for the first hyphen",
       "@set-property hmstitcher0 stitched_output-epoch=" + std::string(kValue) + "\n"},
      {"an underscore for the second hyphen",
       "@set-property hmstitcher0 stitched-output_epoch=" + std::string(kValue) + "\n"},
      {"underscores for both", "@set-properties hmstitcher0 stitched_output_epoch=" + std::string(kValue) + "\n"},
      {"the Pipeline tab's form", Inspected("stitched-output-epoch")},
      {"the Pipeline tab's form with underscores", Inspected("stitched_output_epoch")},
  };
  for (const auto& [what, line] : rows)
    Expect(GivesTheStitcherAnEpoch(line), std::string("gives the stitcher an epoch: ") + what);
}

// The lines that give it none: they are handed on as without the gate.
void TestTheLinesThatGiveNone() {
  const std::string epoch = std::string("hmstitcher0 stitched-output-epoch=") + kValue;
  const std::pair<const char*, std::string> rows[] = {
      {"nothing", ""},
      {"an empty line", "\n"},
      {"a key", "q\n"},
      {"a pause", "@process-pause 3\n"},
      {"a seek", "@seek 60000000000 4\n"},
      {"the stitcher's exposure", "@set-property hmstitcher0 exposure=1.25\n"},
      {"the stitcher's tone, the group form", "@set-properties hmstitcher0 shadow-lift=2;hmstitcher0 exposure=1\n"},
      // Another element's property of the same name is not the stitcher's epoch.
      {"the cropper's property of that name",
       "@set-property playcropper0 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"an element whose name only begins as the stitcher's",
       "@set-property hmstitcher01 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"the stitcher's name in another case",
       "@set-property HMSTITCHER0 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"a property whose name only begins as the epoch's",
       "@set-property hmstitcher0 stitched-output-epochs=" + std::string(kValue) + "\n"},
      // The words in a value are no assignment.
      {"the words in another property's value",
       "@set-property dsplaytracker0 runtime-tuning-config-file=/tmp/" + epoch + "\n"},
      // What the handler does not read as the command, it does not act on.
      {"no `@` before the command", "set-property " + epoch + "\n"},
      {"two `@`", "@@set-property " + epoch + "\n"},
      {"a word that only begins as the command's", "@set-property-now " + epoch + "\n"},
      {"the group's word run into another", "@set-propertiesx " + epoch + "\n"},
      {"the command's word alone", "@set-property\n"},
      {"no assignment", "@set-property hmstitcher0\n"},
      {"no property before the `=`", "@set-property hmstitcher0 =" + std::string(kValue) + "\n"},
      {"no `=`", "@set-property hmstitcher0 stitched-output-epoch\n"},
      // The group form is read whole or not at all: one assignment that does not read makes it no command.
      {"a group with an assignment that does not read", "@set-properties " + epoch + ";exposure\n"},
      {"a group that ends in a `;`", "@set-properties " + epoch + ";\n"},
      {"a group of nothing", "@set-properties\n"},
      // The Pipeline tab's other commands, its set of another property, and sets of other lengths.
      {"the Pipeline tab's graph", "@inspect-pipeline 7 0 1\n"},
      {"the Pipeline tab's set of another property", Inspected("exposure")},
      {"the Pipeline tab's set with a word too few",
       "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " " + Base64("stitched-output-epoch") +
           "\n"},
      {"the Pipeline tab's set with a word too many",
       Inspected("stitched-output-epoch").substr(0, Inspected("stitched-output-epoch").size() - 1) + " more\n"},
      {"the Pipeline tab's set with a property that is no base64",
       "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " stitched-output-epoch " +
           Base64(kValue) + "\n"},
      // A line longer than any command is handed on as it stands.
      {"a line of five thousand bytes", std::string(5000, 'x')},
  };
  for (const auto& [what, line] : rows)
    Expect(!GivesTheStitcherAnEpoch(line), std::string("gives the stitcher no epoch: ") + what);
}

// A run the gate asks: what it answers, the clock, and what was said.
struct Run {
  Answer answer;
  int64_t now_us = 1000;
  int asked = 0;
  std::vector<std::string> said;
  Gate::Run ForTheGate() {
    return {
        [this] {
          ++asked;
          return answer;
        },
        [this] { return now_us; },
        [this](const std::string& line) { said.push_back(line); }};
  }
};

const char kEpochLine[] = "@set-properties hmstitcher0 stitched-output-epoch=2:u315:0,0,0,0,0,0,0,0\n";

void TestTheGate() {
  {
    // A line that gives no epoch is handed on whatever the run says, and the run is not asked.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    for (const char* line : {"q\n", "@seek 1 2\n", "@set-property hmstitcher0 exposure=1\n", "\n"})
      Expect(gate.HandsOn(line), std::string("a line that gives no epoch is handed on: ") + line);
    Expect(run.asked == 0 && run.said.empty(), "and the run is asked nothing for it");
  }
  {
    // An epoch's line with no frame unread: handed on at once.
    Run run;
    run.answer = {false, 30000000};
    Gate gate(run.ForTheGate());
    Expect(gate.HandsOn(kEpochLine), "an epoch's line is handed on where no frame has its mask to read");
    Expect(run.asked == 1 && run.said.empty(), "the run is asked once, and nothing is said");
  }
  {
    // Kept while a frame is unread, however often it is asked about; handed on when none is.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    for (int tick = 0; tick < 50; ++tick) {
      Expect(!gate.HandsOn(kEpochLine), "an epoch's line is kept while a frame has its mask to read");
      run.now_us += 40000;
    }
    Expect(run.asked == 50, "the run is asked at every tick");
    run.answer.unread = false;
    Expect(gate.HandsOn(kEpochLine), "and handed on when the frame has read");
    Expect(run.said.empty(), "with nothing said: the deadline was not met");
    // The next epoch's line begins a wait of its own.
    run.answer.unread = true;
    run.now_us += 29000000;
    Expect(!gate.HandsOn(kEpochLine), "the next epoch's line is kept for its own frame");
    run.now_us += 29000000;
    Expect(!gate.HandsOn(kEpochLine), "and its wait began when it was first asked about, not with the line before it");
    run.now_us += 1000000;
    Expect(gate.HandsOn(kEpochLine), "until the deadline, counted from then");
    Expect(run.said.size() == 1, "and the deadline's line is said once");
  }
  {
    // The deadline: the operation's time, counted from the first time the line is asked about.
    Run run;
    run.answer = {true, 2000000};
    Gate gate(run.ForTheGate());
    Expect(!gate.HandsOn(kEpochLine), "kept at first");
    run.now_us += 1999999;
    Expect(!gate.HandsOn(kEpochLine), "kept a microsecond short of the deadline");
    Expect(run.said.empty(), "nothing is said before the deadline");
    run.now_us += 1;
    Expect(gate.HandsOn(kEpochLine), "handed on at the deadline");
    Expect(
        run.said.size() == 1 &&
            run.said[0] ==
                "The AMD application gives its stitcher an epoch that waited 2000 ms for a frame to read its rink "
                "mask, at the operation's deadline (runtime.amd.operation_timeout_ms)",
        "with its one line: " + (run.said.empty() ? std::string("(nothing)") : run.said[0]));
    Expect(Gate::HandedOnAtTheDeadline(2000) == run.said[0], "which is the gate's own sentence");
  }
  {
    // A run that says no deadline keeps nothing: nothing waits without an end.
    Run run;
    run.answer = {true, 0};
    Gate gate(run.ForTheGate());
    Expect(gate.HandsOn(kEpochLine), "a run that names no deadline keeps no line");
    Expect(run.said.empty(), "and says nothing");
  }
  {
    // A kept line that is followed by a line without an epoch: the gate is asked about the kept one alone,
    // and a line it handed on earlier does not leave a wait behind.
    Run run;
    run.answer = {true, 1000000};
    Gate gate(run.ForTheGate());
    Expect(!gate.HandsOn(kEpochLine), "kept");
    run.now_us += 900000;
    Expect(gate.HandsOn("q\n"), "a line that gives no epoch is handed on, asked about in between");
    Expect(!gate.HandsOn(kEpochLine), "and an epoch's line asked about behind it begins its wait anew");
    run.now_us += 900000;
    Expect(!gate.HandsOn(kEpochLine), "so it is still kept where the first wait's deadline would have passed");
  }
  {
    // A gate with nothing to ask hands every line on.
    Gate gate({});
    Expect(gate.HandsOn(kEpochLine), "a gate that is given no run hands an epoch's line on");
  }
}

std::string WithoutSpace(const std::string& text) {
  std::string out;
  for (const char c : text)
    if (!g_ascii_isspace(c))
      out.push_back(c);
  return out;
}

std::string Read(const char* path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

// How often `part` stands in `code`, both without their space.
int Times(const std::string& code, const std::string& part) {
  int times = 0;
  for (size_t at = code.find(part); at != std::string::npos; at = code.find(part, at + 1))
    ++times;
  return times;
}

const char kSetProperty[] = R"(bool parse_runtime_set_property(
    const std::string& line,
    std::string* element_name,
    std::string* property_name,
    std::string* value) {
  constexpr absl::string_view kCommand = "set-property";
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  std::string rest = trim_ascii(trimmed.substr(kCommand.size()));
  const size_t element_end = rest.find_first_of(" \t");
  if (element_end == std::string::npos) {
    return false;
  }
  *element_name = rest.substr(0, element_end);
  rest = trim_ascii(rest.substr(element_end + 1));
  const size_t equals = rest.find('=');
  if (equals == std::string::npos || equals == 0) {
    return false;
  }
  *property_name = trim_ascii(rest.substr(0, equals));
  *value = trim_ascii(rest.substr(equals + 1));
  return !element_name->empty() && !property_name->empty();
}
)";

const char kSetProperties[] = R"(bool parse_runtime_set_properties(
    const std::string& line,
    std::vector<std::tuple<std::string, std::string, std::string>>* assignments) {
  constexpr absl::string_view kCommand = "set-properties";
  const std::string trimmed = trim_ascii(line);
  if (!assignments || trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  assignments->clear();
  for (absl::string_view item_view : absl::StrSplit(trim_ascii(trimmed.substr(kCommand.size())), ';')) {
    const std::string item(item_view);
    std::string element_name;
    std::string property_name;
    std::string value;
    if (!parse_runtime_set_property("set-property " + item, &element_name, &property_name, &value)) {
      assignments->clear();
      return false;
    }
    assignments->emplace_back(std::move(element_name), std::move(property_name), std::move(value));
  }
  return !assignments->empty();
}
)";

const char kInspectorCommand[] = R"(bool parse_inspector_command(const std::string& line, InspectorCommand* command) {
  if (!command) {
    return false;
  }
  std::istringstream input(trim_ascii(line));
  std::string verb;
  std::string request_id;
  std::string stage;
  std::string generation;
  std::string app_index;
  std::string path;
  std::string property;
  std::string value;
  std::string extra;
  input >> verb >> request_id >> stage >> generation;
  gint64 parsed_stage = 0;
  if (!parse_uint64_strict(request_id, &command->request_id) || command->request_id == 0 ||
      command->request_id > G_MAXINT64 || !parse_int64_strict(stage, &parsed_stage) ||
      parsed_stage < std::numeric_limits<long>::min() || parsed_stage > std::numeric_limits<long>::max() ||
      !parse_uint64_strict(generation, &command->generation) || command->generation == 0 ||
      command->generation > G_MAXINT64) {
    return false;
  }
  command->stage = static_cast<long>(parsed_stage);
  if (verb == "inspect-pipeline") {
    command->kind = InspectorCommandKind::kGraph;
    return !(input >> extra);
  }
  input >> app_index >> path;
  guint64 parsed_app_index = 0;
  if (!parse_uint64_strict(app_index, &parsed_app_index) || parsed_app_index > std::numeric_limits<size_t>::max() ||
      !decode_inspector_token(path, &command->element_path)) {
    return false;
  }
  command->app_index = static_cast<size_t>(parsed_app_index);
  if (verb == "inspect-properties") {
    command->kind = InspectorCommandKind::kProperties;
    return !(input >> extra);
  }
  if (verb != "inspect-set-property") {
    return false;
  }
  input >> property >> value;
  command->kind = InspectorCommandKind::kSetProperty;
  return decode_inspector_token(property, &command->property_name) && decode_inspector_token(value, &command->value) &&
      !(input >> extra);
}
)";

const char kEditable[] = R"(bool inspector_property_editable(const hm::pipeline::GstPropertyInfo& property) {
  // The inspector intentionally exposes a much narrower write surface than
  // GObject's G_PARAM_WRITABLE bit. Only readable scalar properties whose
  // plugin explicitly advertises GST_PARAM_MUTABLE_PLAYING can be edited.
  // Strings, flags, secrets, construct-time and restart-required properties
  // remain observational even if their setters technically exist.
  return property.readable && property.live_writable && !property.secret && !property.unsafe && !property.flags &&
      property.control_kind != hm::pipeline::RuntimeControlKind::Text;
}
)";

const char kReadLine[] = R"(bool PipelineApplication::read_runtime_command_line(std::string* line) {
  char c = 0;
  while (read_stdin_char(&c)) {
    if (c == '\n' || c == '\r') {
      if (line) {
        *line = runtime_command_buffer_;
      }
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return true;
    }
    if (runtime_command_buffer_.size() >= 4096) {
      g_printerr("runtime command failed: command too long\n");
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return false;
    }
    runtime_command_buffer_.push_back(c);
  }
  return false;
}
)";

const char kReadChar[] = R"(bool PipelineApplication::read_stdin_char(char* out) const {
  // This runs on the main loop's timer. A Stop that is handled during the poll
  // must find the loop still turning: check_for_interrupt acts on it from there.
  return hm::application::TakeCommandByte(out);
}
)";

const char kPoll[] = R"(  char c = 0;
  if (runtime_command_active_) {
    std::string line;
    if (read_runtime_command_line(&line)) {
      handle_runtime_command_line(line);
    }
    return TRUE;
  }
  if (!read_stdin_char(&c))
    return TRUE;
)";

const char kCommandKey[] = R"(    case '@':
      runtime_command_active_ = true;
      runtime_command_buffer_.clear();
      {
        std::string line;
        if (read_runtime_command_line(&line)) {
          handle_runtime_command_line(line);
        }
      }
      break;
)";

const char kDispatch[] = R"(  std::vector<std::tuple<std::string, std::string, std::string>> assignments;
  if (parse_runtime_set_properties(line, &assignments)) {
    if (web_rotation_ && web_rotation_->pending()) {
      g_printerr("runtime command failed: rotation-pending\n");
      return false;
    }
    return set_element_properties_runtime(assignments);
  }
  std::string element_name;
  std::string property_name;
  std::string value;
  if (!parse_runtime_set_property(line, &element_name, &property_name, &value)) {
    g_printerr(
        "runtime command failed: expected: set-preview-active <program|stitched|sourceN|none> <generation>, "
        "set-preview-overlays <generation> <players:0|1> <play:0|1> <rink:0|1>, "
        "set-render-window <xid>, set-render-audio-muted <0|1>, capture-preview-frame <main|stitched|sourceN> "
        "<jpg-path>, seek <position-ns> <generation>, seek-relative <delta-ns> <generation>, set-properties "
        "<element property=value;...>, reset-progress-rate <generation>, inspect-pipeline <request-id>, "
        "inspect-properties <request-id> <app-index> <base64-path>, inspect-set-property <request-id> "
        "<app-index> <base64-path> <base64-property> <base64-value>, or set-property <element> <property=value>\n");
    return false;
  }
  if (web_rotation_ && web_rotation_->pending()) {
    g_printerr("runtime command failed: rotation-pending\n");
    return false;
  }
  return set_element_property_runtime(element_name, property_name, value);
}
)";

const char kAllowlist[] =
    R"(inline bool is_allowlisted_runtime_property(std::string_view element_name, std::string_view property_name) {
  return (element_name == "hmstitcher0" &&
          (property_name == "stitched-output-epoch" || property_name == "shadow-lift" ||
           property_name == "shadow-lift-black-point" || property_name == "exposure")) ||
      (element_name == "dsplaytracker0" &&
       (property_name == "draw" || property_name == "runtime-tuning-config-file" ||
        property_name == "fixed-edge-rotation-angle" || property_name == "fixed-edge-rotation-angle-left" ||
        property_name == "fixed-edge-rotation-angle-right" || property_name == "dynamic-acceleration-scaling")) ||
      ((element_name == "playcropper0" || element_name == "playcropper") &&
       (property_name == "fixed-edge-rotation-angle" || property_name == "fixed-edge-rotation-angle-left" ||
        property_name == "fixed-edge-rotation-angle-right" || property_name == "shadow-lift" ||
        property_name == "shadow-lift-black-point" || property_name == "exposure" ||
        property_name == "scoreboard-perspective-polygon" || property_name == "scoreboard-position" ||
        property_name == "scoreboard-reselect" ||
        // Which analytics layers Program bakes. Drawing only: it selects among
        // results the models already produced, and enabling a layer mid-run
        // starts no model and changes no inference schedule.
        property_name == "player-drawing-layers")) ||
      ((element_name == "program_gpu_preview_sink" || element_name == "stitched_gpu_preview_sink" ||
        element_name == "hmstitcher_preview_sink") &&
       (property_name == "show-player-tracking" || property_name == "show-play-tracking" ||
        property_name == "show-rink-mask" || property_name == "player-drawing-layers"));
}
)";

// The application's own text of what the recognizer and the gate were written against. A change of one of
// these is read here first and carried to EpochGate.cpp in the same change: which lines the handler takes
// for a command that sets a property, which elements and properties its list admits, what the Pipeline tab
// may set, in which order the handler asks, and that the poll asks the seam for a byte at every tick.
void TestTheApplicationsText(const char* application, const char* allowlist) {
  const std::string code = WithoutSpace(Read(application));
  const std::string list = WithoutSpace(Read(allowlist));
  Expect(!code.empty(), std::string("the application's source is read: ") + application);
  Expect(!list.empty(), std::string("the list of live properties is read: ") + allowlist);
  const std::pair<const char*, const char*> held[] = {
      {"the single form's parser (parse_runtime_set_property)", kSetProperty},
      {"the group form's parser (parse_runtime_set_properties)", kSetProperties},
      {"the Pipeline tab's parser (parse_inspector_command)", kInspectorCommand},
      {"the Pipeline tab's rule for a property it may set (inspector_property_editable)", kEditable},
      {"the reading of a command's line, which ends at a line feed or a carriage return "
       "(read_runtime_command_line)",
       kReadLine},
      {"the one place the application takes a byte of its input (read_stdin_char)", kReadChar},
      {"the poll: a byte is asked for at every tick, in a command or outside one (event_thread_func)", kPoll},
      {"a command begins at an `@` (event_thread_func)", kCommandKey},
      {"the handler's last two questions, the group form before the single one "
       "(handle_runtime_command_line)",
       kDispatch},
  };
  for (const auto& [what, text] : held)
    Expect(Times(code, WithoutSpace(text)) == 1, std::string("the application has, once, ") + what);
  Expect(
      Times(list, WithoutSpace(kAllowlist)) == 1,
      "the list of live properties is the one the rows were written against");
  // Both forms ask the list before anything is set, with the names as the command wrote them.
  Expect(
      Times(
          code,
          WithoutSpace(
              "if (!replaying_runtime_properties_ && "
              "!hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {")) == 1,
      "the single form asks the list of live properties with the command's own names");
  Expect(
      Times(
          code,
          WithoutSpace(
              "for (const auto& [element_name, property_name, value] : assignments) { if "
              "(!hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {")) == 1,
      "the group form asks it for every assignment");
  // The Pipeline tab sets a property only where its rule admits it, and the rule admits no text property.
  Expect(
      Times(code, WithoutSpace("if (property == properties->end() || !inspector_property_editable(*property)) {")) == 1,
      "the Pipeline tab's set asks its rule before it sets");
  Expect(
      Times(WithoutSpace(kEditable), WithoutSpace("property.control_kind != hm::pipeline::RuntimeControlKind::Text")) ==
          1,
      "and the rule admits no text property, which the epoch's is");
  // The handler asks for the Pipeline tab's commands before the two text forms.
  const size_t inspector = code.find(WithoutSpace("if (trimmed_line.rfind(\"inspect-\", 0) == 0) {"));
  const size_t text_forms = code.find(WithoutSpace(kDispatch));
  Expect(
      inspector != std::string::npos && text_forms != std::string::npos && inspector < text_forms,
      "the handler asks for the Pipeline tab's commands before the two text forms");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " <PipelineApp.cpp> <RuntimePropertyAllowlist.h>" << std::endl;
    return 2;
  }
  TestTheFormsThatGiveAnEpoch();
  TestTheLinesThatGiveNone();
  TestTheGate();
  TestTheApplicationsText(argv[1], argv[2]);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
