// The shift list as a document, the JSON layer below it and the times a person writes. Every game, player and
// number here is made up.
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

// The C library says how much of its memory the process holds since glibc 2.33.
#if defined(__GLIBC__)
#if __GLIBC_PREREQ(2, 33)
#include <malloc.h>
#define SHIFT_DOCUMENTS_TEST_COUNTS_MEMORY 1
#endif
#endif

namespace fs = std::filesystem;
using namespace hm::shifts;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-documents-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

// What a status says, with its code before it.
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

void Times() {
  // A time as a person writes it: seconds, minutes and seconds, hours, minutes and seconds, with up to three
  // digits of a fraction.
  const std::vector<std::pair<std::string, int64_t>> read = {
      {"0", 0},
      {"5", 5000},
      {"59.999", 59999},
      {"60", 60000},
      {"812.5", 812500},
      {"3.25", 3250},
      {"0.001", 1},
      {"0.01", 10},
      {"0.1", 100},
      {"1:00", 60000},
      {"1:00.5", 60500},
      {"00:02.5", 2500},
      {"59:59", 3599000},
      {"0:00:01", 1000},
      {"00:00:00.000", 0},
      {"00:05:50", 350000},
      {"1:02:03.5", 3723500},
      {"0:59:59", 3599000},
      {"1:00:00", 3600000},
      {"23:59:59.999", 86399999},
      {"24:00:00", 86400000},
      {"100:00:00", 360000000},
      {"000001", 1000},
      {"999999", 999999000},
      {"999999:59:59.999", 3599999999999},
      {"123456:59:59.999", 444445199999},
  };
  for (const auto& [text, milliseconds] : read)
    expect(
        ParseTime(text) == milliseconds,
        "The time " + text + " must read as " + std::to_string(milliseconds) + " ms, not as " +
            (ParseTime(text) ? std::to_string(*ParseTime(text)) : std::string("no time")));
  for (const std::string text :
       {"",      " ",      "1:",     ":01",  "1:2",  "0:60",  "1:60:00", "1:00:60", "01:1",    "1:00:00:00", "1.0005",
        "1.",    "1.5s",   "1./",    "1.+5", "-1",   "+1",    "1,5",     "1e0",     "0000001", "1 ",         " 1",
        "1 :2",  "1: 2",   "/1",     "x",    "1:0x", "1:001", "1::2",    ":",       ".",       ".5",         "1.2.3",
        "1:2:3", "1:23:4", "12:345", "0x10", "1_0",  "1\n",   "\t1",     "１"})
    expect(!ParseTime(text), "What is no time must not read as one: [" + text + "]");
  expect(!ParseTime(std::string("1\0", 2)) && !ParseTime(std::string("\0001", 2)), "A NUL is no part of a time");
  // A time is the text it is given and nothing behind it: a piece of a longer text ends where the piece ends.
  const std::string_view longer = "12345:30.567";
  expect(
      ParseTime(longer.substr(0, 2)) == 12000 && ParseTime(longer.substr(0, 5)) == 12345000 &&
          ParseTime(longer.substr(0, 8)) == 740730000 && ParseTime(longer.substr(6, 2)) == 30000 &&
          ParseTime(longer.substr(6, 4)) == 30500 && ParseTime(longer.substr(6, 5)) == 30560 &&
          ParseTime(longer.substr(4, 1)) == 5000 && !ParseTime(longer.substr(0, 6)) && !ParseTime(longer.substr(0, 9)),
      "A piece of a longer text is read to its own end");

  for (const auto& [milliseconds, text] : std::vector<std::pair<int64_t, std::string>>{
           {0, "00:00:00.000"},
           {1, "00:00:00.001"},
           {999, "00:00:00.999"},
           {1000, "00:00:01.000"},
           {59999, "00:00:59.999"},
           {60000, "00:01:00.000"},
           {350000, "00:05:50.000"},
           {3599999, "00:59:59.999"},
           {3723500, "01:02:03.500"},
           {86400000, "24:00:00.000"},
           {360000000, "100:00:00.000"},
           {-1, "-00:00:00.001"},
           {-3723500, "-01:02:03.500"},
           {std::numeric_limits<int64_t>::max(), "2562047788015:12:55.807"},
           {std::numeric_limits<int64_t>::min(), "-2562047788015:12:55.808"},
       })
    expect(
        FormatTime(milliseconds) == text,
        "The time of " + std::to_string(milliseconds) + " ms must be written " + text + ", not " +
            FormatTime(milliseconds));
  // What is written is read back as it was.
  for (int64_t milliseconds : {int64_t{0}, int64_t{1}, int64_t{59999}, int64_t{3723500}, int64_t{86400000}})
    expect(ParseTime(FormatTime(milliseconds)) == milliseconds, "A written time must read back");

  // Seconds as a JSON reader hands them over: the double nearest to what was written.
  const std::vector<std::pair<double, int64_t>> seconds = {
      {0.0, 0},
      {-0.0, 0},
      {7.01, 7010},
      {70.47, 70470},
      {812.0, 812000},
      {0.001, 1},
      {0.1, 100},
      {0.3, 300},
      {994.39, 994390},
      {3630.23, 3630230},
      {86400.0, 86400000},
      {86399.999, 86399999},
      {86400000.0, 86400000000},
  };
  for (const auto& [number, milliseconds] : seconds)
    expect(
        SecondsToMilliseconds(number) == milliseconds,
        "Seconds " + std::to_string(number) + " must be " + std::to_string(milliseconds) + " ms");
  for (const double number :
       {0.1 + 0.2,
        7.0105,
        0.0001,
        0.0005,
        7.010000000000001,
        7.009999999999999,
        1e-300,
        -0.001,
        -1.0,
        86400000.001,
        1e300,
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN()})
    expect(
        !SecondsToMilliseconds(number),
        "Seconds that are no whole milliseconds must not pass: " + std::to_string(number));
  // Every millisecond of the first hundred seconds and of a day's last, written with three decimals and read
  // back by a reader, is itself.
  int64_t wrong = 0;
  for (const int64_t from : {int64_t{0}, kMaximumTimeMs - 100000})
    for (int64_t milliseconds = from; milliseconds <= from + 100000; ++milliseconds) {
      const std::string written =
          std::to_string(milliseconds / 1000) + "." + std::to_string(1000 + milliseconds % 1000).substr(1);
      wrong += SecondsToMilliseconds(std::strtod(written.c_str(), nullptr)) != milliseconds;
    }
  expect(wrong == 0, "Every millisecond written as seconds must read back: " + std::to_string(wrong) + " did not");
}

void Json(const fs::path& root) {
  using json::Fields;
  using json::Node;
  // A document is written indented, its members in their order, and read back as it was.
  Node document = Node::Object();
  document.Set("schema", Node::Text("made-up-v1"));
  document.Set("count", Node::Whole(-5));
  Node list = Node::Array();
  list.Add(Node::Whole(86400000));
  list.Add(Node::Text("a\"b\\c/d\n\t\x01 \xc3\xa9"));
  list.Add(Node::Truth(true));
  list.Add(Node::Truth(false));
  list.Add(Node::Array());
  list.Add(Node::Object());
  document.Set("list", list);
  Node inner = Node::Object();
  inner.Set("confidence", Node::Confidence(0.93));
  document.Set("inner", inner);
  const std::string printed =
      "{\n"
      "  \"schema\" : \"made-up-v1\",\n"
      "  \"count\" : -5,\n"
      "  \"list\" : [\n"
      "    86400000,\n"
      "    \"a\\\"b\\\\c/d\\n\\t\\u0001 \xc3\xa9\",\n"
      "    true,\n"
      "    false,\n"
      "    [],\n"
      "    {    }\n"
      "  ],\n"
      "  \"inner\" : {\n"
      "    \"confidence\" : 0.93000000000000005\n"
      "  }\n"
      "}\n";
  // An empty object is written with the blanks of its place between its braces: the library's way.
  expect(json::Print(document) == printed, "A document must be written indented:\n" + json::Print(document));
  const auto parsed = json::Parse(printed);
  expect(parsed.ok() && json::Print(*parsed) == printed, "What was written must read back as it was");
  expect(json::Print(Node()).empty(), "No node is no text");

  // A confidence is kept to three decimals, and the library prints the nearest double with seventeen digits.
  const std::vector<std::pair<double, std::string>> confidences = {
      {0.93, "0.93000000000000005"},
      {1.0, "1.0"},
      {0.0, "0.0"},
      {0.5, "0.5"},
      {0.001, "0.001"},
      {0.999, "0.999"},
      {0.9994, "0.999"},
      {0.9995, "1.0"},
      {0.9305, "0.93100000000000005"},
      {0.0004, "0.0"},
      {0.123456, "0.123"},
      {2.871, "2.871"},
  };
  for (const auto& [share, text] : confidences) {
    Node holder = Node::Array();
    holder.Add(Node::Confidence(share));
    expect(
        json::Print(holder) == "[\n  " + text + "\n]\n",
        "The confidence " + std::to_string(share) + " must stand in a file as " + text + ": " + json::Print(holder));
  }
  expect(json::RoundedConfidence(0.9305) == 0.931 && json::RoundedConfidence(0.25) == 0.25, "Three decimals are kept");

  // A number written as an integer or as a real: 1 and 1.0 read alike as a real, 5 and 5.0 as a whole number.
  const auto numbers = json::Parse(
      "{\"one\": 1, \"one_real\": 1.0, \"five\": 5, \"five_real\": 5.0, \"five_e\": 0.5e1, \"half\": 5.5, "
      "\"huge\": 1e300, \"gap\": 9007199254740994.0, \"edge\": 9007199254740992.0, \"text\": \"5\", \"truth\": true, "
      "\"nothing\": null, \"list\": [1, 2], \"object\": {}, \"minus\": -0.0}");
  expect(numbers.ok(), "A document of numbers must be read");
  if (numbers.ok()) {
    absl::Status fault;
    Fields fields(*numbers, "", &fault);
    expect(
        fields.Real("one", 0, 1) == 1.0 && fields.Real("one_real", 0, 1) == 1.0 && fields.Real("half", 0, 10) == 5.5,
        "A real is read however it is written");
    expect(
        fields.Whole("five", 0, 9) == 5 && fields.Whole("five_real", 0, 9) == 5 && fields.Whole("five_e", 0, 9) == 5 &&
            fields.Whole("minus", 0, 9) == 0 && fields.Whole("edge", 0, INT64_MAX) == 9007199254740992,
        "A whole number is read however it is written");
    expect(fields.ok() && fault.ok(), "None of these is a fault: " + Said(fault));
    expect(
        numbers->Member("one").IsWhole() && !numbers->Member("one_real").IsWhole() &&
            numbers->Member("one_real").IsNumber() && !numbers->Member("text").IsNumber() &&
            numbers->Member("nothing").IsNull() && !numbers->Member("absent") && numbers->Member("truth").truth(),
        "A node says what it is");
    const std::vector<std::pair<std::function<void(Fields&)>, std::string>> faults = {
        {[](Fields& f) { f.Whole("half", 0, 9); }, "half must be a whole number from 0 to 9"},
        {[](Fields& f) { f.Whole("huge", 0, 9); }, "huge must be a whole number from 0 to 9"},
        {[](Fields& f) { f.Whole("gap", 0, INT64_MAX); }, "gap must be a whole number from 0 to 9223372036854775807"},
        {[](Fields& f) { f.Whole("five", 6, 9); }, "five must be a whole number from 6 to 9"},
        {[](Fields& f) { f.Whole("five", 0, 4); }, "five must be a whole number from 0 to 4"},
        {[](Fields& f) { f.Whole("text", INT64_MIN, INT64_MAX); }, "text must be a whole number"},
        {[](Fields& f) { f.Whole("truth", 0, 9); }, "truth must be a whole number from 0 to 9"},
        {[](Fields& f) { f.Whole("nothing", 0, 9); }, "nothing must be a whole number from 0 to 9"},
        {[](Fields& f) { f.Whole("absent", 0, 9); }, "absent is missing"},
        {[](Fields& f) { f.WholeIf("list", 0, 9); }, "list must be a whole number from 0 to 9"},
        {[](Fields& f) { f.Real("half", 0, 5); }, "half must be a number from 0 to 5"},
        {[](Fields& f) { f.Real("half", 6, 7.5); }, "half must be a number from 6 to 7.5"},
        {[](Fields& f) { f.Real("text", 0, 1); }, "text must be a number from 0 to 1"},
        {[](Fields& f) { f.Real("absent", 0, 1); }, "absent is missing"},
        {[](Fields& f) { f.RealIf("truth", 0, 1); }, "truth must be a number from 0 to 1"},
        {[](Fields& f) { f.Text("five", 8); }, "five must be text of at most 8 bytes"},
        {[](Fields& f) { f.Text("text", 0); }, "text must be text of at most 0 bytes"},
        {[](Fields& f) { f.Text("absent", 8); }, "absent is missing"},
        {[](Fields& f) { f.TextIf("nothing", 8); }, "nothing must be text of at most 8 bytes"},
        {[](Fields& f) { f.Truth("five"); }, "five must be true or false"},
        {[](Fields& f) { f.Truth("absent"); }, "absent is missing"},
        {[](Fields& f) { f.TruthIf("text"); }, "text must be true or false"},
        {[](Fields& f) { f.Array("object", 8); }, "object must be a list"},
        {[](Fields& f) { f.Array("list", 1); }, "list holds more than 1 entries"},
        {[](Fields& f) { f.Array("absent", 1); }, "absent is missing"},
        {[](Fields& f) { f.ArrayIf("five", 1); }, "five must be a list"},
        {[](Fields& f) { f.Object("list"); }, "list must be an object"},
        {[](Fields& f) { f.Object("absent"); }, "absent is missing"},
        {[](Fields& f) { f.ObjectIf("text"); }, "text must be an object"},
        {[](Fields& f) { f.Fail("five", "is not wanted"); }, "five is not wanted"},
    };
    for (const auto& [read, said] : faults) {
      absl::Status status;
      Fields wrong(*numbers, "", &status);
      read(wrong);
      expect(
          !wrong.ok() && status.code() == absl::StatusCode::kInvalidArgument && status.message() == said,
          "A member that is not what it should be must be named: " + said + ", not " + Said(status));
    }
    // What may be left out is left out without a fault, and what is there is read.
    absl::Status optional;
    Fields maybe(*numbers, "", &optional);
    expect(
        !maybe.WholeIf("absent", 0, 9) && !maybe.RealIf("absent", 0, 1) && !maybe.TextIf("absent", 8) &&
            !maybe.TruthIf("absent") && !maybe.ArrayIf("absent", 1) && !maybe.ObjectIf("absent") &&
            maybe.WholeIf("five", 0, 9) == 5 && maybe.TextIf("text", 8) == "5" && maybe.TruthIf("truth") == true &&
            maybe.ArrayIf("list", 2).Size() == 2 && maybe.ObjectIf("object").IsObject() && maybe.Has("five") &&
            !maybe.Has("absent") && optional.ok(),
        "A member that may be left out is read where it is there: " + Said(optional));
    // The first fault stands, and what is read after it answers a zero.
    absl::Status first;
    Fields both(*numbers, "players[3]", &first);
    both.Whole("text", 0, 9);
    expect(
        both.Whole("five", 0, 9) == 0 && both.Text("text", 8).empty() && !both.Array("list", 9).Size(),
        "After a fault nothing is read");
    both.Truth("five");
    expect(
        first.message() == "players[3].text must be a whole number from 0 to 9",
        "The first fault stands: " + Said(first));
    expect(
        both.Place("text") == "players[3].text" && maybe.Place("text") == "text",
        "A member's place is said with its object's");
    // The elements of a list are read by the same rules.
    absl::Status element;
    expect(
        json::WholeElement(numbers->Member("list"), 1, "list[1]", 0, 9, &element) == 2 && element.ok(),
        "An element is read");
    json::WholeElement(numbers->Member("list"), 2, "list[2]", 0, 9, &element);
    expect(
        element.message() == "list[2] must be a whole number from 0 to 9",
        "An element that is not there is a fault: " + Said(element));
    absl::Status words;
    json::TextElement(numbers->Member("list"), 0, "list[0]", 8, &words);
    expect(
        words.message() == "list[0] must be text of at most 8 bytes",
        "A number in a text's place is a fault: " + Said(words));
    // What is not an object has no members.
    absl::Status shape;
    Fields none(numbers->Member("list"), "play", &shape);
    expect(!none.ok() && shape.message() == "play must be an object", "A list is no object: " + Said(shape));
    absl::Status whole;
    Fields top(numbers->Member("five"), "", &whole);
    expect(whole.message() == "the document must be an object", "A number is no document: " + Said(whole));
    // The read that finds a fault answers as every read after it: a zero, no text, a false, a list and an
    // object that hold nothing.
    const auto failing = [&](const std::function<bool(Fields&)>& answers_nothing, const char* what) {
      absl::Status status;
      Fields wrong(*numbers, "", &status);
      expect(answers_nothing(wrong) && !status.ok(), std::string("A read that fails answers nothing: ") + what);
    };
    failing([](Fields& f) { return f.Whole("half", 0, 9) == 0; }, "a whole number");
    failing([](Fields& f) { return f.Whole("absent", 0, 9) == 0; }, "a whole number that is missing");
    failing([](Fields& f) { return f.WholeIf("half", 0, 9) == 0; }, "a whole number that may be left out");
    failing([](Fields& f) { return f.Real("text", 0, 1) == 0.0; }, "a real");
    failing([](Fields& f) { return f.RealIf("half", 0, 5) == 0.0; }, "a real out of its range");
    failing([](Fields& f) { return f.Text("five", 8).empty(); }, "a text");
    failing([](Fields& f) { return f.TextIf("text", 0) == std::string(); }, "a text that is too long");
    failing([](Fields& f) { return !f.Truth("five"); }, "a truth");
    failing([](Fields& f) { return f.TruthIf("text") == false; }, "a truth that may be left out");
    failing(
        [](Fields& f) {
          const Node list = f.Array("object", 8);
          return list.IsArray() && list.Size() == 0;
        },
        "a list");
    failing(
        [](Fields& f) {
          const Node list = f.ArrayIf("list", 1);
          return list.IsArray() && list.Size() == 0;
        },
        "a list that is too long");
    failing(
        [](Fields& f) {
          const Node object = f.Object("list");
          return object.IsObject() && object.Names().empty();
        },
        "an object");
    failing(
        [](Fields& f) {
          const Node object = f.ObjectIf("five");
          return object.IsObject() && object.Names().empty();
        },
        "an object that may be left out");
    failing([](Fields& f) { return f.Real("absent", 0, 1) == 0.0; }, "a real that is missing");
    failing([](Fields& f) { return f.Text("absent", 8).empty(); }, "a text that is missing");
    failing([](Fields& f) { return !f.Truth("absent"); }, "a truth that is missing");
    failing(
        [](Fields& f) {
          const Node list = f.Array("absent", 1);
          return list.IsArray() && list.Size() == 0;
        },
        "a list that is missing");
    failing(
        [](Fields& f) {
          const Node object = f.Object("absent");
          return object.IsObject() && object.Names().empty();
        },
        "an object that is missing");
    // After a fault no member is read, whatever it is and however it is asked for.
    const auto full = json::Parse(
        "{\"count\": 5, \"ratio\": 0.5, \"word\": \"x\", \"flag\": true, \"list\": [1], \"inner\": {\"a\": 1}}");
    expect(full.ok(), "A document of every kind of member must be read");
    if (full.ok()) {
      absl::Status broken;
      Fields rest(*full, "", &broken);
      rest.Whole("word", 0, 9);
      expect(
          rest.Whole("count", 0, 9) == 0 && rest.Real("ratio", 0, 1) == 0 && rest.Text("word", 8).empty() &&
              !rest.Truth("flag") && rest.Array("list", 9).Size() == 0 && rest.Object("inner").Names().empty() &&
              !rest.WholeIf("count", 0, 9) && !rest.RealIf("ratio", 0, 1) && !rest.TextIf("word", 8) &&
              !rest.TruthIf("flag") && !rest.ArrayIf("list", 9) && !rest.ObjectIf("inner") && rest.Has("count") &&
              !rest.ok() && broken.message() == "word must be a whole number from 0 to 9",
          "After a fault no member is read, and the fault stands: " + Said(broken));
      // Before one, each is read as what it is.
      absl::Status sound;
      Fields every(*full, "", &sound);
      expect(
          every.Whole("count", 0, 9) == 5 && every.Real("ratio", 0, 1) == 0.5 && every.Text("word", 8) == "x" &&
              every.Truth("flag") && every.Array("list", 9).Size() == 1 &&
              every.Object("inner").Names() == std::vector<std::string>{"a"} && every.RealIf("count", 0, 9) == 5.0 &&
              every.TruthIf("flag") == true && every.ObjectIf("inner").Member("a").whole() == 1 && sound.ok(),
          "Every kind of member is read: " + Said(sound));
    }
    const auto mixed = json::Parse("[\"x\", 5]");
    absl::Status fine, after;
    expect(
        mixed.ok() && json::TextElement(*mixed, 0, "mixed[0]", 1, &fine) == "x" &&
            json::WholeElement(*mixed, 1, "mixed[1]", 5, 5, &fine) == 5 && fine.ok(),
        "The elements of a list are read at the edges of what they may be: " + Said(fine));
    if (mixed.ok()) {
      json::WholeElement(*mixed, 9, "mixed[9]", 0, 9, &after);
      expect(
          json::WholeElement(*mixed, 1, "mixed[1]", 0, 9, &after) == 0 &&
              json::TextElement(*mixed, 0, "mixed[0]", 8, &after).empty() &&
              after.message() == "mixed[9] must be a whole number from 0 to 9",
          "After a fault no element is read either: " + Said(after));
    }
    // The edges of a range are in it, and a text of the largest size is taken.
    absl::Status edges;
    Fields edge(*numbers, "", &edges);
    expect(
        edge.Whole("five", 5, 9) == 5 && edge.Whole("five", 0, 5) == 5 && edge.Real("half", 5.5, 6) == 5.5 &&
            edge.Real("half", 5, 5.5) == 5.5 && edge.Real("one", 1, 1) == 1.0 && edge.Text("text", 1) == "5" &&
            edge.Array("list", 2).Size() == 2 && edges.ok(),
        "The edges of a range are in it: " + Said(edges));
  }

  // A whole number written as one is read as it stands, also where no double holds it. One written as a real
  // is read up to the largest whole number a double holds without a gap, below zero as above it.
  const auto wide = json::Parse(
      "{\"above\": 9007199254740993, \"most\": 9223372036854775807, \"least\": -9223372036854775808, "
      "\"real_edge\": -9007199254740992.0, \"real_above\": -9007199254740994.0, \"small\": -3}");
  expect(wide.ok(), "A document of wide numbers must be read");
  if (wide.ok()) {
    absl::Status status;
    Fields fields(*wide, "", &status);
    expect(
        fields.Whole("above", INT64_MIN, INT64_MAX) == 9007199254740993 &&
            fields.Whole("most", 0, INT64_MAX) == INT64_MAX && fields.Whole("least", INT64_MIN, 0) == INT64_MIN &&
            fields.Whole("real_edge", INT64_MIN, 0) == -9007199254740992 && fields.Whole("small", -3, -3) == -3 &&
            wide->Member("most").whole() == INT64_MAX && wide->Member("least").real() == -9223372036854775808.0 &&
            status.ok(),
        "A whole number is read as it stands: " + Said(status));
    // A range with one end left open is said with both of its ends.
    fields.Whole("real_above", INT64_MIN, 0);
    expect(
        status.message() == "real_above must be a whole number from -9223372036854775808 to 0",
        "A real past the largest whole double is no whole number: " + Said(status));
    absl::Status open;
    Fields other(*wide, "", &open);
    other.Whole("small", 0, INT64_MAX);
    expect(
        open.message() == "small must be a whole number from 0 to 9223372036854775807",
        "A range that is open above is said with both ends: " + Said(open));
  }

  // The tree of a document that is edited keeps what the edit does not touch, where it stood: members a
  // later version added survive an older version's save.
  auto edited =
      json::Parse("{\"schema\": \"made-up-v1\", \"revision\": 3, \"later\": {\"added\": [1, 2]}, \"own\": \"home\"}");
  expect(edited.ok(), "A document to edit must be read");
  if (edited.ok()) {
    edited->Set("revision", Node::Whole(4));
    edited->Set("teams", Node::Object());
    edited->Remove("own");
    edited->Member("later").Member("added").Add(Node::Whole(3));
    expect(
        json::Print(*edited) ==
            "{\n  \"schema\" : \"made-up-v1\",\n  \"revision\" : 4,\n  \"later\" : {\n    \"added\" : [\n"
            "      1,\n      2,\n      3\n    ]\n  },\n  \"teams\" : {  }\n}\n",
        "An edit must keep the other members and their order:\n" + json::Print(*edited));
    expect(
        edited->Names() == std::vector<std::string>{"schema", "revision", "later", "teams"},
        "An object's members are named in their order");
    // A handle names its node, wherever the node was put.
    Node teams = edited->Member("teams");
    teams.Set("home", Node::Text("x"));
    expect(edited->Member("teams").Member("home").text() == "x", "A handle and the member are one node");
    Node copy = teams;
    copy.Remove("home");
    expect(edited->Member("teams").Names().empty(), "A copied handle names the same node");
  }
  // Reads of a node of another kind answer nothing, and edits of one change nothing.
  Node text = Node::Text("x");
  text.Set("a", Node::Whole(1));
  text.Add(Node::Whole(1));
  text.Remove("a");
  expect(
      text.text() == "x" && text.Names().empty() && text.Size() == 0 && !text.Member("a") && !text.Element(0) &&
          text.whole() == 0 && text.real() == 0 && !text.truth() && Node::Whole(7).text().empty() &&
          Node::Whole(7).real() == 7 && Node::Real(2.5).whole() == 0 && !Node().IsObject() && !Node().IsNull(),
      "A node answers only for what it is");
  Node object = Node::Object();
  object.Set("a", Node());
  expect(object.Names().empty(), "No node is put nowhere");
  // A handle without a node answers for nothing, is copied as one, and is put into no list; a node is null
  // only where the document says null.
  const Node none;
  const Node copied = none;
  Node holder = Node::Array();
  holder.Add(none);
  holder.Add(Node::Whole(1));
  Node other = Node::Object();
  other.Set("a", Node::Whole(1));
  other.Set("b", Node::Truth(false));
  other.Remove("absent");
  expect(
      !copied && !copied.IsText() && !copied.IsNumber() && !copied.IsWhole() && !copied.IsTruth() &&
          !copied.IsArray() && copied.Names().empty() && copied.Size() == 0 && !copied.Member("a") &&
          !copied.Element(0) && copied.text().empty() && copied.whole() == 0 && copied.real() == 0 && !copied.truth() &&
          holder.Size() == 1 && holder.Element(0).whole() == 1 && !holder.Element(1) && !Node::Whole(7).IsNull() &&
          !Node::Object().IsNull() && !Node::Array().IsNull() && !Node::Text("null").IsNull() &&
          !Node::Truth(false).IsNull() && !holder.Member("a") && holder.Names().empty() && other.Size() == 0 &&
          !other.Element(0) && !other.IsArray() && !holder.IsObject() && !other.Member("b").truth() &&
          other.Member("b").IsTruth() && !other.Member("a").IsTruth() && other.Member("a").real() == 1.0 &&
          Node::Real(2.5).real() == 2.5 && !Node::Real(2.5).IsWhole() && Node::Real(2.5).IsNumber() &&
          !Node::Truth(true).IsNumber() && Node::Truth(true).text().empty() && Node::Text("x").whole() == 0 &&
          Node::Truth(true).real() == 0 && Node::Truth(true).whole() == 0 && !Node::Whole(7).truth() &&
          !Node::Real(0.5).truth() && !Node::Text("true").truth() && Node::Text("7").real() == 0 &&
          other.Names() == std::vector<std::string>{"a", "b"},
      "A handle without a node answers for nothing");

  // What is not JSON is refused with the byte it stops at, and nothing of the text.
  for (const auto& [bad, said] : std::vector<std::pair<std::string, std::string>>{
           {"{\"start_ms\": 010}", "byte 14: a number does not begin with a zero"},
           {"{'a': 1}", "byte 2: an object needs a member's name here"},
           {"{\"a\": 1}{}", "byte 9: something follows the value"},
           {"{\"a\": 1, \"a\": 2}", "byte 10: an object names a member twice"},
           {"{\"player\": SOMEBODY}", "byte 12: a value is expected here"},
           {"", "byte 1: the text ends where a value is expected"},
       }) {
    const auto refused = json::Parse(bad);
    expect(
        refused.status().code() == absl::StatusCode::kInvalidArgument && refused.status().message() == said,
        "What is no JSON must be refused: " + said + ", not " + Said(refused.status()));
  }

  // A file is read whole or not at all.
  std::ofstream(root / "small.json") << "{\"a\": 1}";
  const auto small = json::ReadFile(root / "small.json", 8, "a made-up file");
  expect(small.ok() && *small == "{\"a\": 1}", "A file of the largest size is read");
  expect(
      Said(json::ReadFile(root / "small.json", 7, "a made-up file").status()) ==
          "INVALID_ARGUMENT: " + (root / "small.json").string() + " is larger than a made-up file (7 bytes at most)",
      "A file above the largest size is refused");
  expect(
      Said(json::ReadFile(root / "absent.json", 8, "a made-up file").status()) ==
          "NOT_FOUND: " + (root / "absent.json").string() + " is not there",
      "A file that is not there is not found");
  expect(
      absl::IsNotFound(json::ReadFile(root / "small.json" / "below", 8, "a made-up file").status()),
      "A file below a file is not found");
  expect(
      Said(json::ReadFile(root, 8, "a made-up file").status()) ==
          "INVALID_ARGUMENT: " + root.string() + " is not a file",
      "A directory is no file");
  std::ofstream(root / "empty.json");
  const auto empty = json::ReadFile(root / "empty.json", 8, "a made-up file");
  expect(empty.ok() && empty->empty(), "An empty file is read as nothing");
  // A file that may not be opened, and one whose bytes cannot be read, are said with the system's word. A
  // process's own memory file is a regular file that cannot be read from its beginning.
  if (::geteuid() != 0) {
    std::ofstream(root / "closed.json") << "{}";
    fs::permissions(root / "closed.json", fs::perms::none);
    expect(
        Said(json::ReadFile(root / "closed.json", 8, "a made-up file").status()) ==
            "UNKNOWN: cannot open " + (root / "closed.json").string() + ": Permission denied",
        "A file that may not be opened: " + Said(json::ReadFile(root / "closed.json", 8, "a made-up file").status()));
  }
  expect(
      Said(json::ReadFile("/proc/self/mem", 8, "a made-up file").status()) ==
          "UNKNOWN: cannot read /proc/self/mem: Input/output error",
      "A file that cannot be read: " + Said(json::ReadFile("/proc/self/mem", 8, "a made-up file").status()));
  // A file of more than one read's bytes is read whole, and one byte more than the largest size is too many.
  const std::string long_text(200000, 'x');
  std::ofstream(root / "long.json") << long_text;
  const auto long_file = json::ReadFile(root / "long.json", long_text.size(), "a made-up file");
  expect(long_file.ok() && *long_file == long_text, "A file of several reads is read whole");
  expect(
      Said(json::ReadFile(root / "long.json", long_text.size() - 1, "a made-up file").status()) ==
          "INVALID_ARGUMENT: " + (root / "long.json").string() +
              " is larger than a made-up file (199999 bytes at most)",
      "A file one byte above the largest size is refused");
  // The error number an earlier call left says nothing of a read that worked.
  errno = EINTR;
  const auto after_interruption = json::ReadFile(root / "long.json", long_text.size(), "a made-up file");
  errno = 0;
  expect(
      after_interruption.ok() && *after_interruption == long_text,
      "A file is read whole while the error number still says that a call was interrupted");
  // A process whose standard input is closed is given descriptor 0 for the next file it opens: a file like
  // any other.
  const int kept_input = ::dup(STDIN_FILENO);
  ::close(STDIN_FILENO);
  const auto through_zero = json::ReadFile(root / "small.json", 8, "a made-up file");
  if (kept_input >= 0) {
    ::dup2(kept_input, STDIN_FILENO);
    ::close(kept_input);
  }
  expect(
      through_zero.ok() && *through_zero == "{\"a\": 1}",
      "A file is read through descriptor 0: " + Said(through_zero.status()));

  expect(
      json::Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
          json::Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "The hash of bytes is their SHA-256");
}

// A list that holds every member, of a made-up game.
ShiftList Whole() {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.clock.origin_ns = 300000000000;
  list.clock.origin_source = "launch.start-time-ns";
  list.clock.frame_rate = std::pair<int64_t, int64_t>{60000, 1001};
  list.clock.left_offset_ns = 0;
  list.clock.right_offset_ns = 12345678;
  list.clock.input_start_times = json::Node::Object();
  list.clock.input_start_times.Set("CH010002.MP4", json::Node::Whole(102));
  list.clock.first_chapters = {"CH010001.MP4", "CH010002.MP4"};
  list.source.kind = "detected";
  list.source.database = "game-a_telemetry-3.db";
  list.source.run_id = "0f1e2d3c-0000-4000-8000-000000000000";
  list.source.started_utc = "2026-12-01T01:25:00Z";
  list.source.sample_count = 300000;
  ArchiveRecord archive;
  archive.name = "game-a-program_4k_output-with-audio-3.mp4";
  archive.route = "program_4k";
  archive.pairing = "name";
  archive.frames = 299998;
  archive.size = 16000000000;
  archive.start_time_ms = 300000;
  archive.width = 3840;
  archive.height = 2160;
  list.source.archive = archive;
  list.source.evidence = EvidenceRecord{"shifts-3.evidence", std::string(64, 'a'), 150000};
  Generator generator;
  generator.revision = "made-up revision";
  generator.scanner = 1;
  generator.solver = "final-1.0";
  generator.play_model = "play-v1";
  generator.parameters_sha256 = std::string(64, 'b');
  generator.roster_sha256 = std::string(64, 'c');
  list.source.generator = generator;
  TeamReport home;
  home.decided_by = "reads";
  home.matched_numbers = 11;
  home.sweater_rgb = std::array<int64_t, 3>{200, 160, 40};
  home.discovered = {DiscoveredNumber{"21", 37, 9, 0.12}};
  home.replaced = {"75"};
  home.never_read = {"99", "u1"};
  list.home = home;
  TeamReport away;
  away.decided_by = "reads";
  list.away = away;
  list.play_source = "telemetry";
  list.periods = {{1, 371000, 1334000}, {2, 1400000, 2400000}};
  list.play = std::vector<Span>{{371000, 402500}, {431000, 470250}};
  Player seventeen;
  seventeen.side = "home";
  seventeen.number = "17";
  seventeen.role = "skater";
  Shift read;
  read.start_ms = 812500;
  read.end_ms = 871000;
  read.confidence = 0.93;
  read.reads = 7;
  read.votes = 2.8;
  read.posterior = 0.91;
  read.best_look = Look{823417, 31375, {6120, 2210, 188, 412}, {1582, 801, 97, 212}, "17", 0.99};
  Shift guessed;
  guessed.start_ms = 1102000;
  guessed.end_ms = 1160500;
  guessed.confidence = 0.41;
  guessed.inferred = true;
  guessed.reads = 0;
  seventeen.shifts = {read, guessed};
  seventeen.candidates = {Candidate{900000, 912000, "presence", 0.349, 0, 0.775}};
  Player goalie;
  goalie.side = "home";
  goalie.number = "31";
  goalie.role = "goalie";
  Player other;
  other.side = "away";
  other.number = "07";
  other.shifts = {Shift{5000, 65000}};
  list.players = {seventeen, goalie, other};
  list.unnamed = {
      UnnamedRow{"home", "", 1500000, 1560000, std::nullopt, 1},
      UnnamedRow{"", "11", 1700000, 1760000, 6, std::nullopt}};
  list.off_roster = {OffRosterRow{"23", "away", 41}, OffRosterRow{"4", "", 12}};
  list.warnings = {"key frames once a second: fewer looks than the reader was measured with"};
  return list;
}

// The smallest list there is: what an import of nothing but one shift writes.
ShiftList Small() {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "clip";
  list.source.kind = "imported";
  list.source.format = "times";
  list.source.sha256 = std::string(64, '0');
  Player player;
  player.side = "home";
  player.number = "17";
  player.shifts = {Shift{812500, 871000}};
  list.players = {player};
  return list;
}

std::string Printed(const ShiftList& list) {
  const auto text = PrintShiftList(list);
  return text.ok() ? *text : Said(text.status());
}

void Lists(const fs::path& root) {
  const std::string small =
      "{\n"
      "  \"schema\" : \"hstream-shifts-v1\",\n"
      "  \"created_utc\" : \"2026-12-29T03:12:45Z\",\n"
      "  \"game_id\" : \"game-a\",\n"
      "  \"bounds\" : \"clip\",\n"
      "  \"source\" : {\n"
      "    \"kind\" : \"imported\",\n"
      "    \"format\" : \"times\",\n"
      "    \"sha256\" : \"0000000000000000000000000000000000000000000000000000000000000000\"\n"
      "  },\n"
      "  \"players\" : [\n"
      "    {\n"
      "      \"side\" : \"home\",\n"
      "      \"number\" : \"17\",\n"
      "      \"shifts\" : [\n"
      "        {\n"
      "          \"start_ms\" : 812500,\n"
      "          \"end_ms\" : 871000,\n"
      "          \"confidence\" : 1.0,\n"
      "          \"inferred\" : false\n"
      "        }\n"
      "      ]\n"
      "    }\n"
      "  ]\n"
      "}\n";
  expect(Printed(Small()) == small, "The smallest list must be written so:\n" + Printed(Small()));

  // Every member survives a round trip: what is written is read, and written again it is the same text.
  const std::string whole = Printed(Whole());
  const auto read = ParseShiftList(whole);
  expect(read.ok(), "A whole list must be read: " + Said(read.status()));
  if (read.ok()) {
    expect(Printed(*read) == whole, "A whole list must be written again as it was");
    const ShiftList& list = *read;
    const Player& player = list.players[0];
    expect(
        list.created_utc == "2026-12-29T03:12:45Z" && list.game_id == "game-a" && list.bounds == "stay" &&
            list.clock.origin_ns == 300000000000 && list.clock.origin_source == "launch.start-time-ns" &&
            list.clock.frame_rate == std::pair<int64_t, int64_t>{60000, 1001} && list.clock.left_offset_ns == 0 &&
            list.clock.right_offset_ns == 12345678 &&
            list.clock.input_start_times.Member("CH010002.MP4").whole() == 102 &&
            list.clock.first_chapters == std::vector<std::string>{"CH010001.MP4", "CH010002.MP4"},
        "The clock must be read member by member");
    expect(
        list.source.kind == "detected" && list.source.database == "game-a_telemetry-3.db" &&
            list.source.run_id == "0f1e2d3c-0000-4000-8000-000000000000" && list.source.sample_count == 300000 &&
            list.source.archive->name == "game-a-program_4k_output-with-audio-3.mp4" &&
            list.source.archive->route == "program_4k" && list.source.archive->pairing == "name" &&
            list.source.archive->frames == 299998 && list.source.archive->size == 16000000000 &&
            list.source.archive->start_time_ms == 300000 && list.source.archive->width == 3840 &&
            list.source.archive->height == 2160 && list.source.evidence->name == "shifts-3.evidence" &&
            list.source.evidence->looks == 150000 && list.source.generator->solver == "final-1.0" &&
            list.source.generator->scanner == 1 && list.source.generator->roster_sha256 == std::string(64, 'c'),
        "The source must be read member by member");
    expect(
        list.home->decided_by == "reads" && list.home->matched_numbers == 11 &&
            list.home->sweater_rgb == std::array<int64_t, 3>{200, 160, 40} && list.home->discovered.size() == 1 &&
            list.home->discovered[0].number == "21" && list.home->discovered[0].looks == 37 &&
            list.home->discovered[0].segments == 9 && list.home->discovered[0].explained == 0.12 &&
            list.home->replaced == std::vector<std::string>{"75"} &&
            list.home->never_read == std::vector<std::string>{"99", "u1"} && list.away->discovered.empty(),
        "A side's report must be read member by member");
    expect(
        list.play_source == "telemetry" && list.periods.size() == 2 && list.periods[1].number == 2 &&
            list.periods[1].start_ms == 1400000 && list.play->size() == 2 && (*list.play)[1].end_ms == 470250,
        "Play and periods must be read");
    expect(
        list.players.size() == 3 && player.side == "home" && player.number == "17" && player.role == "skater" &&
            player.shifts.size() == 2 && player.shifts[0].start_ms == 812500 && player.shifts[0].end_ms == 871000 &&
            player.shifts[0].confidence == 0.93 && !player.shifts[0].inferred && player.shifts[0].reads == 7 &&
            player.shifts[0].votes == 2.8 && player.shifts[0].posterior == 0.91 &&
            player.shifts[0].best_look->time_ms == 823417 && player.shifts[0].best_look->sample_id == 31375 &&
            player.shifts[0].best_look->box == std::array<int64_t, 4>{6120, 2210, 188, 412} &&
            player.shifts[0].best_look->archive_box == std::array<int64_t, 4>{1582, 801, 97, 212} &&
            player.shifts[0].best_look->text == "17" && player.shifts[0].best_look->confidence == 0.99 &&
            player.shifts[1].inferred && player.shifts[1].reads == 0 && !player.shifts[1].votes &&
            !player.shifts[1].best_look && player.candidates.size() == 1 &&
            player.candidates[0].decoder == "presence" && player.candidates[0].confidence == 0.349 &&
            player.candidates[0].reads == 0 && player.candidates[0].posterior == 0.775 &&
            list.players[1].role == "goalie" && list.players[1].shifts.empty() && list.players[2].number == "07" &&
            list.players[2].role.empty() && list.players[2].shifts[0].confidence == 1.0,
        "The players must be read member by member");
    expect(
        list.unnamed.size() == 2 && list.unnamed[0].side == "home" && list.unnamed[0].empty_places == 1 &&
            !list.unnamed[0].reads && list.unnamed[1].side.empty() && list.unnamed[1].number == "11" &&
            list.unnamed[1].reads == 6 && list.off_roster.size() == 2 && list.off_roster[0].side == "away" &&
            list.off_roster[0].reads == 41 && list.off_roster[1].side.empty() && list.warnings.size() == 1,
        "What was not named and what was warned of must be read");
  }
  const auto again = ParseShiftList(small);
  expect(
      again.ok() && Printed(*again) == small && !again->play && again->clock.origin_source.empty() && !again->home,
      "The smallest list must read back");

  // A confidence written as 1 and as 1.0 is the same confidence, and a time written as a real the same time.
  std::string spelled = small;
  spelled.replace(spelled.find("1.0"), 3, "1");
  spelled.replace(spelled.find("812500"), 6, "812500.0");
  spelled.replace(spelled.find("871000"), 6, "8.71e5");
  const auto same = ParseShiftList(spelled);
  expect(same.ok() && Printed(*same) == small, "Numbers written the other way must read alike: " + Said(same.status()));

  // A member this build does not know is passed over, wherever it stands.
  std::string extended = small;
  extended.replace(extended.find("  \"bounds\""), 0, "  \"added_later\" : {\"deep\" : [1, {\"x\" : null}]},\n");
  extended.replace(extended.find("          \"start_ms\""), 0, "          \"flag\" : true,\n");
  extended.replace(extended.find("    \"kind\""), 0, "    \"more\" : \"x\",\n");
  const auto newer = ParseShiftList(extended);
  expect(
      newer.ok() && Printed(*newer) == small,
      "A member of a later version must be passed over: " + Said(newer.status()));

  // Another schema is refused by its name; a text that is no JSON is damage.
  const auto with_schema = [&](const std::string& schema) {
    std::string text = small;
    text.replace(text.find("\"hstream-shifts-v1\""), 19, schema);
    return Said(ParseShiftList(text).status());
  };
  const std::string reads = "and this build reads hstream-shifts-v1";
  expect(
      with_schema("\"hstream-shifts-v2\"") ==
          "INVALID_ARGUMENT: is not a shift list this build reads: its schema is hstream-shifts-v2, " + reads,
      "A later schema is refused by its name: " + with_schema("\"hstream-shifts-v2\""));
  expect(
      with_schema("\"hstream-shift-roster-v1\"") ==
          "INVALID_ARGUMENT: is not a shift list this build reads: its schema is hstream-shift-roster-v1, " + reads,
      "Another document is refused by its name");
  for (const std::string& schema : std::vector<std::string>{
           "\"SOMEBODY's list\"",
           "\"\"",
           "\"Hstream-shifts-v1\"",
           "\"hstream-shifts-v1 \"",
           "\"" + std::string(65, 'a') + "\""})
    expect(
        with_schema(schema) == "INVALID_ARGUMENT: is not a shift list: its schema is no schema's name, " + reads,
        "A schema that is no schema's name is not repeated: " + with_schema(schema));
  for (const std::string schema : {"1", "null", "[\"hstream-shifts-v1\"]", "{}"})
    expect(
        with_schema(schema) == "INVALID_ARGUMENT: is not a shift list: it has no schema, " + reads,
        "A schema that is no text is none: " + with_schema(schema));
  std::string schemaless = small;
  schemaless.replace(
      schemaless.find("  \"schema\""), schemaless.find("  \"created_utc\"") - schemaless.find("  \"schema\""), "");
  expect(
      Said(ParseShiftList(schemaless).status()) == "INVALID_ARGUMENT: is not a shift list: it has no schema, " + reads,
      "A document without a schema is refused");
  expect(
      Said(ParseShiftList("[]").status()) == "INVALID_ARGUMENT: is not a shift list: it is not an object",
      "A list is no document");
  expect(
      Said(ParseShiftList("17").status()) == "INVALID_ARGUMENT: is not a shift list: it is not an object",
      "A number is no document");
  expect(
      Said(ParseShiftList(small.substr(0, small.size() - 3)).status()) ==
          "DATA_LOSS: is not JSON: byte " + std::to_string(small.size() - 2) + ": the text ends inside an object",
      "A text that is cut short is damage: " + Said(ParseShiftList(small.substr(0, small.size() - 3)).status()));
  expect(
      Said(ParseShiftList("").status()) == "DATA_LOSS: is not JSON: byte 1: the text ends where a value is expected",
      "No text is damage");
  expect(
      Said(ParseShiftList(small + std::string(kMaximumShiftListBytes, ' ')).status()) ==
          "INVALID_ARGUMENT: is larger than a shift list (4194304 bytes at most)",
      "A text above four megabytes is refused before it is read");
  expect(
      ParseShiftList(small + std::string(kMaximumShiftListBytes - small.size(), ' ')).ok(),
      "Four megabytes to the byte are read");

  // From a file, each fault with the file's path before it.
  std::ofstream(root / "imported-a.json") << small;
  const auto from_file = ReadShiftList(root / "imported-a.json");
  expect(from_file.ok() && Printed(*from_file) == small, "A list must be read from its file");
  std::ofstream(root / "other.json") << "{\"schema\": \"hstream-shifts-v9\"}";
  expect(
      Said(ReadShiftList(root / "other.json").status()) ==
          "INVALID_ARGUMENT: " + (root / "other.json").string() +
              ": is not a shift list this build reads: its schema is hstream-shifts-v9, " + reads,
      "A file of another schema is refused by the file's name and the schema's");
  std::ofstream(root / "cut.json") << small.substr(0, 40);
  expect(
      Said(ReadShiftList(root / "cut.json").status()) ==
          "DATA_LOSS: " + (root / "cut.json").string() + ": is not JSON: byte 41: the text ends inside a string",
      "A damaged file is named: " + Said(ReadShiftList(root / "cut.json").status()));
  expect(
      Said(ReadShiftList(root / "absent.json").status()) ==
          "NOT_FOUND: " + (root / "absent.json").string() + " is not there",
      "A list that is not there is not found");
  std::ofstream(root / "large.json") << small + std::string(kMaximumShiftListBytes, ' ');
  expect(
      Said(ReadShiftList(root / "large.json").status()) ==
          "INVALID_ARGUMENT: " + (root / "large.json").string() +
              " is larger than a shift list (4194304 bytes at most)",
      "A file above four megabytes is refused");
}

// One rule: a change of a list that breaks it, and what is said.
struct Broken {
  std::function<void(ShiftList&)> change;
  std::string said;
};

void Rules() {
  expect(
      ValidateShiftList(Whole()).ok() && ValidateShiftList(Small()).ok(), "The two lists of this test keep every rule");
  const auto many = [](size_t count, int64_t length = 10) {
    std::vector<Span> spans;
    for (size_t i = 0; i < count; ++i)
      spans.push_back({static_cast<int64_t>(i) * length, static_cast<int64_t>(i) * length + length});
    return spans;
  };
  const std::string number = "must be a player's number: one or two digits, or u1 to u9";
  const std::string time = "must be a whole number from 0 to 86400000";
  const std::string count = "must be a whole number from 0 to 1099511627776";
  const std::string share = "must be a number from 0 to 1";
  const std::string hash = "must be a SHA-256 as 64 hexadecimal digits";
  const std::string file = "must be a file's name without a path";
  const std::vector<Broken> rows = {
      {[](ShiftList& l) { l.created_utc = "2026-12-29 03:12:45"; },
       "created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ"},
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03:12:45+01"; },
       "created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ"},
      {[](ShiftList& l) { l.created_utc = ""; }, "created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ"},
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03:12:4xZ"; },
       "created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ"},
      {[](ShiftList& l) { l.game_id = ""; }, "game_id must be the game's id: a line of at most 255 bytes"},
      {[](ShiftList& l) { l.game_id = std::string(256, 'g'); },
       "game_id must be the game's id: a line of at most 255 bytes"},
      {[](ShiftList& l) { l.game_id = "game\na"; }, "game_id must be the game's id: a line of at most 255 bytes"},
      {[](ShiftList& l) { l.bounds = "stays"; }, "bounds must be stay or clip"},
      {[](ShiftList& l) { l.bounds = ""; }, "bounds must be stay or clip"},
      // The clock.
      {[](ShiftList& l) { l.clock.origin_source = ""; },
       "clock must have origin_ns and origin_source together or neither"},
      {[](ShiftList& l) { l.clock.origin_ns.reset(); },
       "clock must have origin_ns and origin_source together or neither"},
      {[](ShiftList& l) { l.clock.origin_ns = -1; }, "clock.origin_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.origin_ns = 86400000000001; },
       "clock.origin_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.origin_source = "Launch"; },
       "clock.origin_source must name where the origin was read"},
      {[](ShiftList& l) { l.clock.origin_source = "a person's word"; },
       "clock.origin_source must name where the origin was read"},
      {[](ShiftList& l) { l.clock.origin_source = std::string(65, 'a'); },
       "clock.origin_source must name where the origin was read"},
      {[](ShiftList& l) { l.clock.frame_rate->first = 0; },
       "clock.frame_rate[0] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.clock.frame_rate->second = 1000001; },
       "clock.frame_rate[1] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.clock.left_offset_ns = -1; },
       "clock.left_offset_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.right_offset_ns = 86400000000001; },
       "clock.right_offset_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.input_start_times = json::Node::Array(); },
       "clock.input_start_times must be an object"},
      {[](ShiftList& l) { l.clock.input_start_times.Set("a/b.MP4", json::Node::Whole(1)); },
       "clock.input_start_times must name each start by its chapter's file name"},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Truth(true)); },
       "clock.input_start_times must give each start as a number or as a time's text"},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Text("a\nb")); },
       "clock.input_start_times must give each start as a number or as a time's text"},
      {[](ShiftList& l) {
         for (int i = 0; i < 64; ++i)
           l.clock.input_start_times.Set("CH" + std::to_string(i) + ".MP4", json::Node::Text("00:01:42"));
       },
       "clock.input_start_times holds more than 64 entries"},
      {[](ShiftList& l) { l.clock.first_chapters.assign(9, "CH010001.MP4"); },
       "clock.first_chapters holds more than 8 entries"},
      {[](ShiftList& l) { l.clock.first_chapters[1] = "cam2/CH010002.MP4"; }, "clock.first_chapters[1] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = ""; }, "clock.first_chapters[0] " + file},
      // The source.
      {[](ShiftList& l) { l.source.kind = "found"; }, "source.kind must be detected or imported"},
      {[](ShiftList& l) { l.source.database = "/games/game-a/game-a_telemetry-3.db"; }, "source.database " + file},
      {[](ShiftList& l) { l.source.database = ""; }, "source.database " + file},
      {[](ShiftList& l) { l.source.database = ".."; }, "source.database " + file},
      {[](ShiftList& l) { l.source.database = std::string(256, 'd'); }, "source.database " + file},
      {[](ShiftList& l) { l.source.run_id = ""; }, "source.run_id must be the run's identifier"},
      {[](ShiftList& l) { l.source.run_id = "run of a person"; }, "source.run_id must be the run's identifier"},
      {[](ShiftList& l) { l.source.run_id = std::string(65, 'r'); }, "source.run_id must be the run's identifier"},
      {[](ShiftList& l) { l.source.started_utc = std::string(33, '2'); }, "source.started_utc must be a time's text"},
      {[](ShiftList& l) { l.source.sample_count.reset(); }, "source.sample_count is missing"},
      {[](ShiftList& l) { l.source.sample_count = -1; }, "source.sample_count " + count},
      {[](ShiftList& l) { l.source.format = "table"; }, "source of a detected list has no format and no sha256"},
      {[](ShiftList& l) { l.source.sha256 = std::string(64, 'a'); },
       "source of a detected list has no format and no sha256"},
      {[](ShiftList& l) { l.source.archive->name = "sub/archive.mp4"; }, "source.archive.name " + file},
      {[](ShiftList& l) { l.source.archive->route = "Program 4K"; },
       "source.archive.route must be a route as an archive's name spells it"},
      {[](ShiftList& l) { l.source.archive->pairing = "guessed"; },
       "source.archive.pairing must be name, receipt or asserted"},
      {[](ShiftList& l) { l.source.archive->frames = -1; }, "source.archive.frames " + count},
      {[](ShiftList& l) { l.source.archive->size = -1; },
       "source.archive.size must be a whole number from 0 to 9007199254740992"},
      {[](ShiftList& l) { l.source.archive->start_time_ms = 86400001; }, "source.archive.start_time_ms " + time},
      {[](ShiftList& l) { l.source.archive->width = 0; },
       "source.archive.width must be a whole number from 1 to 65536"},
      {[](ShiftList& l) { l.source.archive->height = 65537; },
       "source.archive.height must be a whole number from 1 to 65536"},
      {[](ShiftList& l) { l.source.evidence->name = "a/b"; }, "source.evidence.name " + file},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(63, 'a'); }, "source.evidence.sha256 " + hash},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(64, 'A'); }, "source.evidence.sha256 " + hash},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(64, 'g'); }, "source.evidence.sha256 " + hash},
      {[](ShiftList& l) { l.source.evidence->looks = -1; }, "source.evidence.looks " + count},
      {[](ShiftList& l) { l.source.generator->revision = std::string(129, 'r'); },
       "source.generator.revision must be a line of at most 128 characters"},
      {[](ShiftList& l) { l.source.generator->solver = "a\tb"; },
       "source.generator.solver must be a line of at most 128 characters"},
      {[](ShiftList& l) { l.source.generator->play_model = "a\x7f"; },
       "source.generator.play_model must be a line of at most 128 characters"},
      {[](ShiftList& l) { l.source.generator->scanner = -1; }, "source.generator.scanner " + count},
      {[](ShiftList& l) { l.source.generator->parameters_sha256 = "abc"; },
       "source.generator.parameters_sha256 " + hash},
      {[](ShiftList& l) { l.source.generator->roster_sha256 = "abc"; }, "source.generator.roster_sha256 " + hash},
      // A side's report.
      {[](ShiftList& l) { l.home->decided_by = std::string(257, 'r'); },
       "teams.home.decided_by must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.away->decided_by = "two\nlines"; },
       "teams.away.decided_by must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.home->matched_numbers = 129; },
       "teams.home.matched_numbers must be a whole number from 0 to 128"},
      {[](ShiftList& l) { (*l.home->sweater_rgb)[2] = 256; },
       "teams.home.sweater_rgb[2] must be a whole number from 0 to 255"},
      {[](ShiftList& l) { (*l.home->sweater_rgb)[0] = -1; },
       "teams.home.sweater_rgb[0] must be a whole number from 0 to 255"},
      {[](ShiftList& l) { l.home->discovered[0].number = "121"; }, "teams.home.discovered[0].number " + number},
      {[](ShiftList& l) { l.home->discovered[0].looks = -1; }, "teams.home.discovered[0].looks " + count},
      {[](ShiftList& l) { l.home->discovered[0].segments = -1; }, "teams.home.discovered[0].segments " + count},
      {[](ShiftList& l) { l.home->discovered[0].explained = 1.5; }, "teams.home.discovered[0].explained " + share},
      {[](ShiftList& l) { l.home->discovered.assign(129, DiscoveredNumber{"21"}); },
       "teams.home.discovered holds more than 128 entries"},
      {[](ShiftList& l) { l.home->replaced = {"7", "seven"}; }, "teams.home.replaced[1] " + number},
      {[](ShiftList& l) { l.home->replaced.assign(129, "7"); }, "teams.home.replaced holds more than 128 entries"},
      {[](ShiftList& l) { l.home->never_read = {""}; }, "teams.home.never_read[0] " + number},
      {[](ShiftList& l) { l.away->never_read.assign(129, "7"); }, "teams.away.never_read holds more than 128 entries"},
      // Play and periods.
      {[](ShiftList& l) { l.play_source = ""; }, "play_source must name where the play and the periods come from"},
      {[](ShiftList& l) { l.play_source = "A Person"; },
       "play_source must name where the play and the periods come from"},
      {[](ShiftList& l) {
         l.play.reset();
         l.periods.clear();
       },
       "play_source belongs to a list that carries play or periods"},
      {[](ShiftList& l) { l.periods[0].number = 0; }, "periods[0].number must be a whole number from 1 to 99"},
      {[](ShiftList& l) { l.periods[1].number = 100; }, "periods[1].number must be a whole number from 1 to 99"},
      {[](ShiftList& l) { l.periods[1].number = 1; }, "periods[1].number must be above the period's before it"},
      {[](ShiftList& l) { l.periods[1].start_ms = 1333999; },
       "periods[1].start_ms must not be before the end of the period before it"},
      {[](ShiftList& l) { l.periods[0].end_ms = 371000; }, "periods[0].end_ms must be after periods[0].start_ms"},
      {[](ShiftList& l) { l.periods[0].start_ms = -1; }, "periods[0].start_ms " + time},
      {[](ShiftList& l) { l.periods.assign(17, Period{1, 0, 1}); }, "periods holds more than 16 entries"},
      {[](ShiftList& l) { (*l.play)[0].start_ms = -1; }, "play[0][0] " + time},
      {[](ShiftList& l) { (*l.play)[1].end_ms = 86400001; }, "play[1][1] " + time},
      {[](ShiftList& l) { (*l.play)[0].end_ms = 371000; }, "play[0][1] must be after play[0][0]"},
      {[](ShiftList& l) { (*l.play)[1].start_ms = 402499; },
       "play[1][0] must not be before the end of the stretch before it"},
      {[&](ShiftList& l) { l.play = many(4097); }, "play holds more than 4096 entries"},
      // Players.
      {[](ShiftList& l) { l.players[0].side = "Home"; }, "players[0].side must be home or away"},
      {[](ShiftList& l) { l.players[2].side = ""; }, "players[2].side must be home or away"},
      {[](ShiftList& l) { l.players[0].number = "117"; }, "players[0].number " + number},
      {[](ShiftList& l) { l.players[0].number = ""; }, "players[0].number " + number},
      {[](ShiftList& l) { l.players[0].number = "u0"; }, "players[0].number " + number},
      {[](ShiftList& l) { l.players[0].number = "17 SOMEBODY"; }, "players[0].number " + number},
      {[](ShiftList& l) { l.players[1].role = "coach"; }, "players[1].role must be skater or goalie"},
      {[](ShiftList& l) { l.players[1].number = "17"; }, "players[1] is a player the list already holds"},
      {[](ShiftList& l) { l.players[0].shifts[0].start_ms = -1; }, "players[0].shifts[0].start_ms " + time},
      {[](ShiftList& l) { l.players[0].shifts[1].end_ms = 86400001; }, "players[0].shifts[1].end_ms " + time},
      {[](ShiftList& l) { l.players[0].shifts[0].end_ms = 812500; },
       "players[0].shifts[0].end_ms must be after players[0].shifts[0].start_ms"},
      {[](ShiftList& l) { l.players[0].shifts[0].end_ms = 812499; },
       "players[0].shifts[0].end_ms must be after players[0].shifts[0].start_ms"},
      {[](ShiftList& l) { l.players[0].shifts[1].start_ms = 812499; },
       "players[0].shifts[1].start_ms must not be before the shift before it"},
      {[](ShiftList& l) { l.players[0].shifts[0].confidence = 1.001; }, "players[0].shifts[0].confidence " + share},
      {[](ShiftList& l) { l.players[0].shifts[0].confidence = -0.001; }, "players[0].shifts[0].confidence " + share},
      {[](ShiftList& l) { l.players[0].shifts[0].confidence = std::nan(""); },
       "players[0].shifts[0].confidence " + share},
      {[](ShiftList& l) { l.players[0].shifts[0].reads = -1; }, "players[0].shifts[0].reads " + count},
      {[](ShiftList& l) { l.players[0].shifts[0].votes = 16.5; },
       "players[0].shifts[0].votes must be a number from 0 to 16"},
      {[](ShiftList& l) { l.players[0].shifts[0].posterior = 1.5; }, "players[0].shifts[0].posterior " + share},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->time_ms = 812499; },
       "players[0].shifts[0].best_look.time_ms must be inside its shift"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->time_ms = 871000; },
       "players[0].shifts[0].best_look.time_ms must be inside its shift"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->sample_id = 0; },
       "players[0].shifts[0].best_look.sample_id must be a whole number from 1 to 1099511627776"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->box[0] = -1000001; },
       "players[0].shifts[0].best_look.box[0] must be a whole number from -1000000 to 1000000"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->box[1] = 1000001; },
       "players[0].shifts[0].best_look.box[1] must be a whole number from -1000000 to 1000000"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->box[2] = 0; },
       "players[0].shifts[0].best_look.box[2] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->archive_box[3] = 0; },
       "players[0].shifts[0].best_look.archive_box[3] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = "u1"; },
       "players[0].shifts[0].best_look.text must be the one or two digits that were read"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = ""; },
       "players[0].shifts[0].best_look.text must be the one or two digits that were read"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = "171"; },
       "players[0].shifts[0].best_look.text must be the one or two digits that were read"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->confidence = 2; },
       "players[0].shifts[0].best_look.confidence " + share},
      {[](ShiftList& l) { l.players[2].shifts.assign(257, Shift{5000, 65000}); },
       "players[2].shifts holds more than 256 entries"},
      {[](ShiftList& l) { l.players[0].candidates[0].end_ms = 900000; },
       "players[0].candidates[0].end_ms must be after players[0].candidates[0].start_ms"},
      {[](ShiftList& l) { l.players[0].candidates[0].decoder = "Decoder P"; },
       "players[0].candidates[0].decoder must name the decoder that showed it"},
      {[](ShiftList& l) { l.players[0].candidates[0].decoder = ""; },
       "players[0].candidates[0].decoder must name the decoder that showed it"},
      {[](ShiftList& l) { l.players[0].candidates[0].confidence = 1.5; },
       "players[0].candidates[0].confidence " + share},
      {[](ShiftList& l) { l.players[0].candidates[0].reads = -1; }, "players[0].candidates[0].reads " + count},
      {[](ShiftList& l) { l.players[0].candidates[0].posterior = -0.5; },
       "players[0].candidates[0].posterior " + share},
      {[](ShiftList& l) { l.players[0].candidates.push_back(Candidate{899999, 912000, "paths", 0.3}); },
       "players[0].candidates[1].start_ms must not be before the candidate before it"},
      {[](ShiftList& l) { l.players[0].candidates.assign(257, Candidate{900000, 912000, "paths", 0.3}); },
       "players[0].candidates holds more than 256 entries"},
      {[](ShiftList& l) {
         l.players.clear();
         for (int i = 0; i < 65; ++i)
           l.players.push_back(Player{"away", std::to_string(i)});
       },
       "players holds more than 64 players of one side"},
      // What was not named.
      {[](ShiftList& l) { l.unnamed[0].number = "11"; }, "unnamed[0] must have a side, or no side and a number"},
      {[](ShiftList& l) { l.unnamed[1].number = ""; }, "unnamed[1] must have a side, or no side and a number"},
      {[](ShiftList& l) { l.unnamed[0].side = "neither"; }, "unnamed[0].side must be home or away"},
      {[](ShiftList& l) { l.unnamed[1].number = "x"; }, "unnamed[1].number " + number},
      {[](ShiftList& l) { l.unnamed[0].start_ms = 1560000; }, "unnamed[0].end_ms must be after unnamed[0].start_ms"},
      {[](ShiftList& l) { l.unnamed[1].end_ms = 86400001; }, "unnamed[1].end_ms " + time},
      {[](ShiftList& l) { l.unnamed[1].reads = -1; }, "unnamed[1].reads " + count},
      {[](ShiftList& l) { l.unnamed[0].empty_places = 0; }, "unnamed[0].slots must be a whole number from 1 to 9"},
      {[](ShiftList& l) { l.unnamed[0].empty_places = 10; }, "unnamed[0].slots must be a whole number from 1 to 9"},
      {[](ShiftList& l) { l.unnamed.assign(4097, UnnamedRow{"home", "", 0, 1}); },
       "unnamed holds more than 4096 entries"},
      {[](ShiftList& l) { l.off_roster[0].number = "23a"; }, "off_roster[0].number " + number},
      {[](ShiftList& l) { l.off_roster[1].side = "left"; }, "off_roster[1].side must be home or away"},
      {[](ShiftList& l) { l.off_roster[0].reads = -1; }, "off_roster[0].reads " + count},
      {[](ShiftList& l) { l.off_roster.assign(257, OffRosterRow{"23", "", 1}); },
       "off_roster holds more than 256 entries"},
      {[](ShiftList& l) { l.warnings.assign(65, "a warning"); }, "warnings holds more than 64 entries"},
      {[](ShiftList& l) { l.warnings[0] = std::string(257, 'w'); },
       "warnings[0] must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.warnings[0] = ""; }, "warnings[0] must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.warnings[0] = "first\nsecond"; }, "warnings[0] must be a line of at most 256 characters"},
      // A text that is not UTF-8, in each place a list holds a free text: a byte of another encoding, a
      // character cut short, an overlong form, half of a surrogate pair, a value above U+10FFFF. It is said to
      // be that, whatever else the member has to be.
      {[](ShiftList& l) { l.game_id = "game-\xe9"; }, "game_id must be UTF-8"},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH\xe9.MP4", json::Node::Whole(1)); },
       "clock.input_start_times must be UTF-8"},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Text("00:01:4\xff")); },
       "clock.input_start_times must be UTF-8"},
      {[](ShiftList& l) { l.clock.first_chapters[1] = "CH\xc3.MP4"; }, "clock.first_chapters[1] must be UTF-8"},
      {[](ShiftList& l) { l.source.database = "game-\xe9_telemetry-3.db"; }, "source.database must be UTF-8"},
      {[](ShiftList& l) { l.source.started_utc = "2026\x80"; }, "source.started_utc must be UTF-8"},
      {[](ShiftList& l) { l.source.archive->name = "x\xff.mp4"; }, "source.archive.name must be UTF-8"},
      {[](ShiftList& l) { l.source.evidence->name = "shifts-3\xfe.evidence"; }, "source.evidence.name must be UTF-8"},
      {[](ShiftList& l) { l.source.generator->revision = "r\xc0\xaf"; }, "source.generator.revision must be UTF-8"},
      {[](ShiftList& l) { l.source.generator->solver = "s\xed\xa0\x80"; }, "source.generator.solver must be UTF-8"},
      {[](ShiftList& l) { l.source.generator->play_model = "p\xf4\x90\x80\x80"; },
       "source.generator.play_model must be UTF-8"},
      {[](ShiftList& l) { l.home->decided_by = "reads\xe2\x82"; }, "teams.home.decided_by must be UTF-8"},
      {[](ShiftList& l) { l.away->decided_by = "\xbf"; }, "teams.away.decided_by must be UTF-8"},
      {[](ShiftList& l) { l.warnings[0] = "caf\xe9"; }, "warnings[0] must be UTF-8"},
      // Bytes that are no characters are not counted as none: such a text is not a short line.
      {[](ShiftList& l) { l.warnings[0] = std::string(2000, '\x80'); }, "warnings[0] must be UTF-8"},
  };
  for (const Broken& row : rows) {
    ShiftList list = Whole();
    row.change(list);
    const absl::Status status = ValidateShiftList(list);
    expect(
        status.code() == absl::StatusCode::kInvalidArgument && status.message() == row.said,
        "A broken rule must be named: " + row.said + ", not " + Said(status));
    // A list that breaks a rule is not written, and one written by hand with the fault is not read.
    expect(
        Said(PrintShiftList(list).status()) == Said(status),
        "A list that breaks a rule must not be written: " + row.said);
  }
  // The other kind of source: what an imported list has to say and must not.
  const std::vector<Broken> imported = {
      {[](ShiftList& l) { l.source.format = ""; }, "source.format must name the format that was imported"},
      {[](ShiftList& l) { l.source.format = "Hand Sheet"; }, "source.format must name the format that was imported"},
      {[](ShiftList& l) { l.source.sha256 = ""; }, "source.sha256 must be a SHA-256 as 64 hexadecimal digits"},
      {[](ShiftList& l) { l.source.database = "game-a_telemetry-3.db"; }, "source of an imported list names no run"},
      {[](ShiftList& l) { l.source.run_id = "run"; }, "source of an imported list names no run"},
      {[](ShiftList& l) { l.source.started_utc = "2026"; }, "source of an imported list names no run"},
      {[](ShiftList& l) { l.source.sample_count = 5; }, "source of an imported list names no run"},
      {[](ShiftList& l) { l.source.evidence = EvidenceRecord{"e", std::string(64, 'a'), 1}; },
       "source of an imported list names no run"},
      {[](ShiftList& l) { l.source.generator = Generator{}; }, "source of an imported list names no run"},
      {[](ShiftList& l) { l.play_source = "telemetry"; }, "play_source belongs to a list that carries play or periods"},
      {[](ShiftList& l) { l.play.emplace(); }, "play_source must name where the play and the periods come from"},
      {[](ShiftList& l) { l.periods = {{1, 0, 1}}; }, "play_source must name where the play and the periods come from"},
  };
  for (const Broken& row : imported) {
    ShiftList list = Small();
    row.change(list);
    const absl::Status status = ValidateShiftList(list);
    expect(
        status.message() == row.said,
        "A broken rule of an import must be named: " + row.said + ", not " + Said(status));
  }

  // The limits to the entry: what is at a limit is taken.
  ShiftList full = Small();
  full.players[0].shifts.assign(256, Shift{5000, 65000});
  full.players[0].candidates.assign(256, Candidate{900000, 912000, "paths", 0.3});
  full.play = many(4096);
  full.play_source = "imported";
  full.periods.clear();
  for (int i = 0; i < 16; ++i)
    full.periods.push_back({i + 1, i * 10, i * 10 + 10});
  full.unnamed.assign(4096, UnnamedRow{"home", "", 0, 1});
  full.off_roster.assign(256, OffRosterRow{"23", "", 1});
  full.warnings.assign(64, std::string(256, 'w'));
  full.warnings[0] = "";
  for (int i = 0; i < 256; ++i)
    full.warnings[0] += "\xc3\xa9";
  full.players.resize(1);
  full.players[0].number = "00";
  for (int i = 1; i < 64; ++i)
    full.players.push_back(Player{"home", std::to_string(i)});
  for (int i = 0; i < 64; ++i)
    full.players.push_back(Player{"away", std::to_string(i)});
  expect(ValidateShiftList(full).ok(), "A list at its limits keeps the rules: " + Said(ValidateShiftList(full)));
  const auto full_text = PrintShiftList(full);
  expect(full_text.ok() && ParseShiftList(*full_text).ok(), "A list at its limits is written and read");
  // A list of many players at their limits is more text than a list may be: the bytes are the limit met first.
  for (auto& player : full.players) {
    player.shifts.assign(256, Shift{5000, 65000, 0.5, false, 3, 2.5, 0.5});
    player.candidates.assign(256, Candidate{900000, 912000, "paths", 0.3, 4, 0.5});
  }
  expect(ValidateShiftList(full).ok(), "Every player at the limit keeps the rules");
  expect(
      Said(PrintShiftList(full).status()) ==
          "INVALID_ARGUMENT: the list is larger than a shift list may be (4194304 bytes at most)",
      "A list above four megabytes is not written: " + Said(PrintShiftList(full).status()));

  // The numbers a player can wear and the two sides.
  for (const std::string good : {"0", "7", "07", "00", "17", "99", "u1", "u9"})
    expect(IsPlayerNumber(good), "A player's number: " + good);
  for (const std::string bad :
       {"", "100", "007", "u0", "u10", "u", "U1", "1u", "a", "7 ", " 7", "-7", "+7", "7.", "1a", "١"})
    expect(!IsPlayerNumber(bad), "No player's number: [" + bad + "]");
  expect(
      IsSide("home") && IsSide("away") && !IsSide("Home") && !IsSide("") && !IsSide("home ") && !IsSide("A"),
      "The two sides");
  const auto key = ParsePlayerKey("home:07");
  expect(key && key->side == "home" && key->number == "07", "A player is written SIDE:NUMBER");
  for (const std::string bad : {"home", "home:", ":17", "home:117", "left:17", "home:17:1", "home 17", "", "home:u0"})
    expect(!ParsePlayerKey(bad), "No player: [" + bad + "]");

  // What a text of the wrong kind in a member's place says, member by member: the text of a list and not its
  // struct is what a reader meets.
  const std::string small = Printed(Small());
  const auto changed = [&](const std::string& from, const std::string& to) {
    std::string text = small;
    const size_t at = text.find(from);
    if (at == std::string::npos)
      return std::string("the test's text has no ") + from;
    text.replace(at, from.size(), to);
    return Said(ParseShiftList(text).status());
  };
  const std::vector<std::vector<std::string>> texts = {
      {"\"start_ms\" : 812500", "\"start_ms\" : \"00:13:32\"", "players[0].shifts[0].start_ms must be a whole number"},
      {"\"start_ms\" : 812500", "\"start_ms\" : 812500.5", "players[0].shifts[0].start_ms must be a whole number"},
      {"\"start_ms\" : 812500,", "", "players[0].shifts[0].start_ms is missing"},
      {"\"end_ms\" : 871000", "\"end_ms\" : null", "players[0].shifts[0].end_ms must be a whole number"},
      {"\"confidence\" : 1.0",
       "\"confidence\" : \"high\"",
       "players[0].shifts[0].confidence must be a number from 0 to 1"},
      {"\"confidence\" : 1.0", "\"confidence\" : 1.5", "players[0].shifts[0].confidence must be a number from 0 to 1"},
      {"\"confidence\" : 1.0,", "", "players[0].shifts[0].confidence is missing"},
      {"\"inferred\" : false", "\"inferred\" : 0", "players[0].shifts[0].inferred must be true or false"},
      {",\n          \"inferred\" : false", "", "players[0].shifts[0].inferred is missing"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"reads\" : \"7\"",
       "players[0].shifts[0].reads must be a whole number"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"votes\" : 17",
       "players[0].shifts[0].votes must be a number from 0 to 16"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"posterior\" : true",
       "players[0].shifts[0].posterior must be a number from 0 to 1"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : 7",
       "players[0].shifts[0].best_look must be an object"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : {}",
       "players[0].shifts[0].best_look.time_ms is missing"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : {\"time_ms\": 812600, \"sample_id\": 5, \"box\": [1, 2, 3]}",
       "players[0].shifts[0].best_look.box must be a box: left, top, width, height"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : {\"time_ms\": 812600, \"sample_id\": 5, \"box\": [1, 2, 3, 4, 5]}",
       "players[0].shifts[0].best_look.box holds more than 4 entries"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : {\"time_ms\": 812600, \"sample_id\": 5, \"box\": [1, 2, \"3\", 4]}",
       "players[0].shifts[0].best_look.box[2] must be a whole number"},
      {"\"inferred\" : false",
       "\"inferred\" : false, \"best_look\" : {\"time_ms\": 812600, \"sample_id\": 5, \"box\": [1, 2, 3, 4], "
       "\"archive_box\": [1, 2, 3, 4], \"text\": 17, \"confidence\": 1}",
       "players[0].shifts[0].best_look.text must be text of at most 1024 bytes"},
      {"\"shifts\" : [", "\"shifts\" : 7, \"more\" : [", "players[0].shifts must be a list"},
      {"\"shifts\" : [", "\"more\" : [", "players[0].shifts is missing"},
      {"\"number\" : \"17\"", "\"number\" : 17", "players[0].number must be text of at most 1024 bytes"},
      {"\"number\" : \"17\",", "", "players[0].number is missing"},
      {"\"side\" : \"home\",", "", "players[0].side is missing"},
      {"\"number\" : \"17\"",
       "\"number\" : \"17\", \"role\" : 1",
       "players[0].role must be text of at most 1024 bytes"},
      {"\"number\" : \"17\"", "\"number\" : \"17\", \"candidates\" : {}", "players[0].candidates must be a list"},
      {"\"number\" : \"17\"",
       "\"number\" : \"17\", \"candidates\" : [7]",
       "players[0].candidates[0] must be an object"},
      {"\"number\" : \"17\"",
       "\"number\" : \"17\", \"candidates\" : [{\"start_ms\": 1, \"end_ms\": 2}]",
       "players[0].candidates[0].decoder is missing"},
      {"\"players\" : [", "\"players\" : {}, \"more\" : [", "players must be a list"},
      {"\"players\" : [", "\"more\" : [", "players is missing"},
      {"    {\n      \"side\"", "    7, {\n      \"side\"", "players[0] must be an object"},
      {"\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"clock\" : []", "clock must be an object"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"origin_ns\": \"5\"}",
       "clock.origin_ns must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"frame_rate\": [60000]}",
       "clock.frame_rate must be two whole numbers: frames and seconds"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"frame_rate\": [60000, 1001, 1]}",
       "clock.frame_rate holds more than 2 entries"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"frame_rate\": [60000, 1001.5]}",
       "clock.frame_rate[1] must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"frame_rate\": [60000.5, 1001]}",
       "clock.frame_rate[0] must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"input_start_times\": 5}",
       "clock.input_start_times must be an object"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"first_chapters\": [\"a\", 5]}",
       "clock.first_chapters[1] must be text of at most 1024 bytes"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"clock\" : {\"first_chapters\": \"a\"}",
       "clock.first_chapters must be a list"},
      {"\"kind\" : \"imported\",", "", "source.kind is missing"},
      {"\"kind\" : \"imported\"", "\"kind\" : 1", "source.kind must be text of at most 1024 bytes"},
      {"\"format\" : \"times\"", "\"format\" : \"times\", \"archive\" : \"a.mp4\"", "source.archive must be an object"},
      {"\"format\" : \"times\"", "\"format\" : \"times\", \"archive\" : {}", "source.archive.name is missing"},
      {"\"format\" : \"times\"",
       "\"format\" : \"times\", \"archive\" : {\"name\": \"a.mp4\", \"size\": \"1\"}",
       "source.archive.size must be a whole number"},
      {"\"format\" : \"times\"",
       "\"format\" : \"times\", \"evidence\" : {\"name\": \"e\"}",
       "source.evidence.sha256 is missing"},
      {"\"format\" : \"times\"",
       "\"format\" : \"times\", \"generator\" : {\"revision\": \"r\"}",
       "source.generator.solver is missing"},
      {"\"bounds\" : \"clip\"", "\"bounds\" : 1", "bounds must be text of at most 1024 bytes"},
      {"\"bounds\" : \"clip\",", "", "bounds is missing"},
      {"\"game_id\" : \"game-a\",", "", "game_id is missing"},
      {"\"created_utc\" : \"2026-12-29T03:12:45Z\",", "", "created_utc is missing"},
      {"\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"teams\" : []", "teams must be an object"},
      {"\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"teams\" : {\"home\": 1}", "teams.home must be an object"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"away\": {\"sweater_rgb\": [1, 2]}}",
       "teams.away.sweater_rgb must be three numbers: red, green, blue"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"away\": {\"sweater_rgb\": [1, 2, 3, 4]}}",
       "teams.away.sweater_rgb holds more than 3 entries"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"away\": {\"sweater_rgb\": [1, \"2\", 3]}}",
       "teams.away.sweater_rgb[1] must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"away\": {\"discovered\": [{}]}}",
       "teams.away.discovered[0].number is missing"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"away\": {\"never_read\": [7]}}",
       "teams.away.never_read[0] must be text of at most 1024 bytes"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"play\" : [[1, 2, 3]]",
       "play[0] must be a stretch of play: its start and its end"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"play\" : [7]",
       "play[0] must be a stretch of play: its start and its end"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"play\" : [[1, \"2\"]]",
       "play[0][1] must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"play\" : [[1, 2], [\"3\", 4]]",
       "play[1][0] must be a whole number"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"teams\" : {\"home\": {\"sweater_rgb\": [1, 2]}}",
       "teams.home.sweater_rgb must be three numbers: red, green, blue"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"periods\" : [{\"number\": 1}]",
       "periods[0].start_ms is missing"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"unnamed\" : [{\"side\": \"home\"}]",
       "unnamed[0].start_ms is missing"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"off_roster\" : [{\"number\": \"4\"}]",
       "off_roster[0].reads is missing"},
      {"\"bounds\" : \"clip\"",
       "\"bounds\" : \"clip\", \"warnings\" : [\"a\", 2]",
       "warnings[1] must be text of at most 1024 bytes"},
      {"\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"warnings\" : \"a\"", "warnings must be a list"},
      // A rule that the struct breaks is said of the text too.
      {"\"number\" : \"17\"", "\"number\" : \"17 SOMEBODY\"", "players[0].number " + number},
      {"\"end_ms\" : 871000",
       "\"end_ms\" : 812500",
       "players[0].shifts[0].end_ms must be after players[0].shifts[0].start_ms"},
  };
  for (const auto& row : texts)
    expect(
        changed(row[0], row[1]) == "INVALID_ARGUMENT: " + row[2],
        "A member that is not what it should be must be named: " + row[2] + ", not " + changed(row[0], row[1]));
  // Nothing that is said of a list repeats what the list holds there.
  expect(
      changed("\"number\" : \"17\"", "\"number\" : \"17 SOMEBODY\"").find("SOMEBODY") == std::string::npos,
      "A fault names the member and not its text");
  // More entries than a list may hold are refused before they are read.
  const auto repeated = [&](const std::string& entry, size_t count) {
    std::string text;
    for (size_t i = 0; i < count; ++i)
      text += (i ? ", " : "") + entry;
    return text;
  };
  expect(
      changed(
          "\"bounds\" : \"clip\"",
          "\"bounds\" : \"clip\", \"play_source\" : \"x\", \"play\" : [" + repeated("[1, 2]", 4097) + "]") ==
          "INVALID_ARGUMENT: play holds more than 4096 entries",
      "More stretches of play than a list may hold");
  expect(
      changed("\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"warnings\" : [" + repeated("\"w\"", 65) + "]") ==
          "INVALID_ARGUMENT: warnings holds more than 64 entries",
      "More warnings than a list may hold");
  expect(
      changed("\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"unnamed\" : [" + repeated("{}", 4097) + "]") ==
          "INVALID_ARGUMENT: unnamed holds more than 4096 entries",
      "More unnamed rows than a list may hold");
  expect(
      changed("\"players\" : [", "\"players\" : [" + repeated("{}", 129) + ", ") ==
          "INVALID_ARGUMENT: players holds more than 128 entries",
      "More players than two sides may have");
  expect(
      changed("\"shifts\" : [", "\"shifts\" : [" + repeated("{}", 257) + ", ") ==
          "INVALID_ARGUMENT: players[0].shifts holds more than 256 entries",
      "More shifts than a player may have");
  expect(
      changed("\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"periods\" : [" + repeated("{}", 17) + "]") ==
          "INVALID_ARGUMENT: periods holds more than 16 entries",
      "More periods than a list may hold");
  expect(
      changed("\"bounds\" : \"clip\"", "\"bounds\" : \"clip\", \"off_roster\" : [" + repeated("{}", 257) + "]") ==
          "INVALID_ARGUMENT: off_roster holds more than 256 entries",
      "More numbers on no roster than a list may hold");

  // Lengths: what spans cover is counted once, and what they share with play is in play.
  expect(CoveredMilliseconds({}) == 0 && CoveredMilliseconds({{10, 30}}) == 20, "One span covers its length");
  expect(CoveredMilliseconds({{10, 30}, {40, 50}}) == 30, "Two spans apart cover both lengths");
  expect(
      CoveredMilliseconds({{40, 50}, {10, 30}, {20, 45}}) == 40, "Spans that overlap cover their union, in any order");
  expect(CoveredMilliseconds({{10, 30}, {10, 30}, {12, 20}}) == 20, "A span inside another adds nothing");
  expect(CoveredMilliseconds({{10, 30}, {30, 40}}) == 30, "Spans that touch cover both");
  const std::vector<Span> play = {{0, 100}, {200, 300}};
  expect(
      PlayedMilliseconds({{50, 250}}, play) == 100,
      "A span over a stoppage is in play for what lies in the two stretches");
  expect(
      PlayedMilliseconds({{100, 200}}, play) == 0 && PlayedMilliseconds({{50, 60}}, {}) == 0,
      "A span in a stoppage is not in play");
  expect(
      PlayedMilliseconds({{50, 250}, {60, 90}, {240, 400}}, play) == 150, "Play that two spans cover is counted once");
  expect(PlayedMilliseconds({{0, 300}}, play) == 200 && PlayedMilliseconds({}, play) == 0, "All the play there is");
  expect(
      PlayedMilliseconds({{10, 20}}, {{200, 300}}) == 0 && PlayedMilliseconds({{250, 260}}, {{0, 100}}) == 0 &&
          PlayedMilliseconds({{10, 20}, {400, 500}}, {{200, 300}, {600, 700}}) == 0,
      "A span that ends before the play begins, or begins after it ends, is not in play");
  expect(
      PlayedMilliseconds({{10, 250}}, {{200, 300}, {900, 1000}}) == 50,
      "Play far from a span takes nothing from what the span has of other play");
}

// Each member by itself: the whole list is written as one text that is held byte for byte, what a list leaves
// out is neither written nor read as anything, and a side's report is written for the side that has one.
void Members() {
  const std::string whole =
      "{\n"
      "  \"schema\" : \"hstream-shifts-v1\",\n"
      "  \"created_utc\" : \"2026-12-29T03:12:45Z\",\n"
      "  \"game_id\" : \"game-a\",\n"
      "  \"bounds\" : \"stay\",\n"
      "  \"clock\" : {\n"
      "    \"origin_ns\" : 300000000000,\n"
      "    \"origin_source\" : \"launch.start-time-ns\",\n"
      "    \"frame_rate\" : [\n"
      "      60000,\n"
      "      1001\n"
      "    ],\n"
      "    \"left_offset_ns\" : 0,\n"
      "    \"right_offset_ns\" : 12345678,\n"
      "    \"input_start_times\" : {\n"
      "      \"CH010002.MP4\" : 102\n"
      "    },\n"
      "    \"first_chapters\" : [\n"
      "      \"CH010001.MP4\",\n"
      "      \"CH010002.MP4\"\n"
      "    ]\n"
      "  },\n"
      "  \"source\" : {\n"
      "    \"kind\" : \"detected\",\n"
      "    \"database\" : \"game-a_telemetry-3.db\",\n"
      "    \"run_id\" : \"0f1e2d3c-0000-4000-8000-000000000000\",\n"
      "    \"started_utc\" : \"2026-12-01T01:25:00Z\",\n"
      "    \"sample_count\" : 300000,\n"
      "    \"archive\" : {\n"
      "      \"name\" : \"game-a-program_4k_output-with-audio-3.mp4\",\n"
      "      \"route\" : \"program_4k\",\n"
      "      \"pairing\" : \"name\",\n"
      "      \"frames\" : 299998,\n"
      "      \"size\" : 16000000000,\n"
      "      \"start_time_ms\" : 300000,\n"
      "      \"width\" : 3840,\n"
      "      \"height\" : 2160\n"
      "    },\n"
      "    \"evidence\" : {\n"
      "      \"name\" : \"shifts-3.evidence\",\n"
      "      \"sha256\" : \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\n"
      "      \"looks\" : 150000\n"
      "    },\n"
      "    \"generator\" : {\n"
      "      \"revision\" : \"made-up revision\",\n"
      "      \"scanner\" : 1,\n"
      "      \"solver\" : \"final-1.0\",\n"
      "      \"play_model\" : \"play-v1\",\n"
      "      \"parameters_sha256\" : \"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\n"
      "      \"roster_sha256\" : \"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\"\n"
      "    }\n"
      "  },\n"
      "  \"teams\" : {\n"
      "    \"home\" : {\n"
      "      \"decided_by\" : \"reads\",\n"
      "      \"matched_numbers\" : 11,\n"
      "      \"sweater_rgb\" : [\n"
      "        200,\n"
      "        160,\n"
      "        40\n"
      "      ],\n"
      "      \"discovered\" : [\n"
      "        {\n"
      "          \"number\" : \"21\",\n"
      "          \"looks\" : 37,\n"
      "          \"segments\" : 9,\n"
      "          \"explained\" : 0.12\n"
      "        }\n"
      "      ],\n"
      "      \"replaced\" : [\n"
      "        \"75\"\n"
      "      ],\n"
      "      \"never_read\" : [\n"
      "        \"99\",\n"
      "        \"u1\"\n"
      "      ]\n"
      "    },\n"
      "    \"away\" : {\n"
      "      \"decided_by\" : \"reads\"\n"
      "    }\n"
      "  },\n"
      "  \"play_source\" : \"telemetry\",\n"
      "  \"periods\" : [\n"
      "    {\n"
      "      \"number\" : 1,\n"
      "      \"start_ms\" : 371000,\n"
      "      \"end_ms\" : 1334000\n"
      "    },\n"
      "    {\n"
      "      \"number\" : 2,\n"
      "      \"start_ms\" : 1400000,\n"
      "      \"end_ms\" : 2400000\n"
      "    }\n"
      "  ],\n"
      "  \"play\" : [\n"
      "    [\n"
      "      371000,\n"
      "      402500\n"
      "    ],\n"
      "    [\n"
      "      431000,\n"
      "      470250\n"
      "    ]\n"
      "  ],\n"
      "  \"players\" : [\n"
      "    {\n"
      "      \"side\" : \"home\",\n"
      "      \"number\" : \"17\",\n"
      "      \"role\" : \"skater\",\n"
      "      \"shifts\" : [\n"
      "        {\n"
      "          \"start_ms\" : 812500,\n"
      "          \"end_ms\" : 871000,\n"
      "          \"confidence\" : 0.93000000000000005,\n"
      "          \"inferred\" : false,\n"
      "          \"reads\" : 7,\n"
      "          \"votes\" : 2.7999999999999998,\n"
      "          \"posterior\" : 0.91000000000000003,\n"
      "          \"best_look\" : {\n"
      "            \"time_ms\" : 823417,\n"
      "            \"sample_id\" : 31375,\n"
      "            \"box\" : [\n"
      "              6120,\n"
      "              2210,\n"
      "              188,\n"
      "              412\n"
      "            ],\n"
      "            \"archive_box\" : [\n"
      "              1582,\n"
      "              801,\n"
      "              97,\n"
      "              212\n"
      "            ],\n"
      "            \"text\" : \"17\",\n"
      "            \"confidence\" : 0.98999999999999999\n"
      "          }\n"
      "        },\n"
      "        {\n"
      "          \"start_ms\" : 1102000,\n"
      "          \"end_ms\" : 1160500,\n"
      "          \"confidence\" : 0.40999999999999998,\n"
      "          \"inferred\" : true,\n"
      "          \"reads\" : 0\n"
      "        }\n"
      "      ],\n"
      "      \"candidates\" : [\n"
      "        {\n"
      "          \"start_ms\" : 900000,\n"
      "          \"end_ms\" : 912000,\n"
      "          \"decoder\" : \"presence\",\n"
      "          \"confidence\" : 0.34899999999999998,\n"
      "          \"reads\" : 0,\n"
      "          \"posterior\" : 0.77500000000000002\n"
      "        }\n"
      "      ]\n"
      "    },\n"
      "    {\n"
      "      \"side\" : \"home\",\n"
      "      \"number\" : \"31\",\n"
      "      \"role\" : \"goalie\",\n"
      "      \"shifts\" : []\n"
      "    },\n"
      "    {\n"
      "      \"side\" : \"away\",\n"
      "      \"number\" : \"07\",\n"
      "      \"shifts\" : [\n"
      "        {\n"
      "          \"start_ms\" : 5000,\n"
      "          \"end_ms\" : 65000,\n"
      "          \"confidence\" : 1.0,\n"
      "          \"inferred\" : false\n"
      "        }\n"
      "      ]\n"
      "    }\n"
      "  ],\n"
      "  \"unnamed\" : [\n"
      "    {\n"
      "      \"side\" : \"home\",\n"
      "      \"start_ms\" : 1500000,\n"
      "      \"end_ms\" : 1560000,\n"
      "      \"slots\" : 1\n"
      "    },\n"
      "    {\n"
      "      \"number\" : \"11\",\n"
      "      \"start_ms\" : 1700000,\n"
      "      \"end_ms\" : 1760000,\n"
      "      \"reads\" : 6\n"
      "    }\n"
      "  ],\n"
      "  \"off_roster\" : [\n"
      "    {\n"
      "      \"number\" : \"23\",\n"
      "      \"side\" : \"away\",\n"
      "      \"reads\" : 41\n"
      "    },\n"
      "    {\n"
      "      \"number\" : \"4\",\n"
      "      \"reads\" : 12\n"
      "    }\n"
      "  ],\n"
      "  \"warnings\" : [\n"
      "    \"key frames once a second: fewer looks than the reader was measured with\"\n"
      "  ]\n"
      "}\n";
  expect(Printed(Whole()) == whole, "The whole list must be written so:\n" + Printed(Whole()));
  const auto read = ParseShiftList(whole);
  expect(read.ok(), "The whole list's text must be read: " + Said(read.status()));
  if (read.ok())
    expect(
        read->source.started_utc == "2026-12-01T01:25:00Z" && read->source.evidence->sha256 == std::string(64, 'a') &&
            read->source.generator->revision == "made-up revision" && read->source.generator->play_model == "play-v1" &&
            read->source.generator->parameters_sha256 == std::string(64, 'b') &&
            read->warnings[0] == "key frames once a second: fewer looks than the reader was measured with" &&
            read->off_roster[0].number == "23" && read->off_roster[1].number == "4" &&
            read->off_roster[1].reads == 12 && read->unnamed[0].start_ms == 1500000 &&
            read->unnamed[0].end_ms == 1560000 && read->unnamed[1].start_ms == 1700000 &&
            read->periods[0].number == 1 && read->periods[0].start_ms == 371000 && read->periods[0].end_ms == 1334000 &&
            read->periods[1].end_ms == 2400000 && (*read->play)[0].start_ms == 371000 &&
            (*read->play)[0].end_ms == 402500 && (*read->play)[1].start_ms == 431000 &&
            read->players[0].shifts[1].start_ms == 1102000 && read->players[0].shifts[1].end_ms == 1160500 &&
            read->players[0].shifts[1].confidence == 0.41 && read->players[0].candidates[0].start_ms == 900000 &&
            read->players[0].candidates[0].end_ms == 912000 && read->players[1].side == "home" &&
            read->players[1].number == "31" && read->players[2].side == "away" &&
            read->players[2].shifts[0].start_ms == 5000 && read->players[2].shifts[0].end_ms == 65000 &&
            read->away->decided_by == "reads",
        "The members the round trip does not name must be read too");

  // A list without its optional members: none is written, and none is read as anything.
  ShiftList lean = Whole();
  lean.clock.frame_rate.reset();
  lean.clock.left_offset_ns.reset();
  lean.clock.right_offset_ns.reset();
  lean.clock.input_start_times = json::Node();
  lean.clock.first_chapters.clear();
  lean.source.started_utc.clear();
  lean.source.archive->route.clear();
  lean.source.archive->pairing.clear();
  lean.source.archive->frames.reset();
  lean.source.archive->size.reset();
  lean.source.archive->start_time_ms.reset();
  lean.source.archive->width.reset();
  lean.source.archive->height.reset();
  lean.source.generator->scanner.reset();
  lean.source.generator->parameters_sha256.clear();
  lean.source.generator->roster_sha256.clear();
  lean.home->decided_by.clear();
  lean.home->matched_numbers.reset();
  lean.home->sweater_rgb.reset();
  lean.home->discovered = {DiscoveredNumber{"21"}};
  lean.home->replaced.clear();
  lean.home->never_read.clear();
  lean.away.reset();
  lean.players[0].role.clear();
  lean.players[0].shifts[0].reads.reset();
  lean.players[0].shifts[0].votes.reset();
  lean.players[0].shifts[0].posterior.reset();
  lean.players[0].shifts[0].best_look.reset();
  lean.players[0].candidates[0].reads.reset();
  lean.players[0].candidates[0].posterior.reset();
  lean.unnamed[1].reads.reset();
  lean.off_roster[0].side.clear();
  const std::string lean_text = Printed(lean);
  for (const char* member :
       {"frame_rate",    "left_offset_ns", "right_offset_ns", "input_start_times", "first_chapters",
        "started_utc",   "\"route\"",      "pairing",         "\"frames\"",        "\"size\"",
        "start_time_ms", "width",          "height",          "scanner",           "parameters_sha256",
        "roster_sha256", "decided_by",     "matched_numbers", "sweater_rgb",       "segments",
        "explained",     "replaced",       "never_read",      "\"away\" : {",      "\"role\" : \"skater\"",
        "votes",         "best_look",      "posterior"})
    expect(
        lean_text.find(member) == std::string::npos,
        std::string("A member a list leaves out is not written: ") + member);
  const auto lean_read = ParseShiftList(lean_text);
  expect(lean_read.ok() && Printed(*lean_read) == lean_text, "A lean list must read back: " + Said(lean_read.status()));
  if (lean_read.ok()) {
    const ShiftList& l = *lean_read;
    expect(
        !l.clock.frame_rate && !l.clock.left_offset_ns && !l.clock.right_offset_ns && !l.clock.input_start_times &&
            l.clock.first_chapters.empty() && l.clock.origin_ns == 300000000000,
        "A clock's members that are left out are read as left out");
    expect(
        l.source.started_utc.empty() && l.source.format.empty() && l.source.sha256.empty() &&
            l.source.archive->route.empty() && l.source.archive->pairing.empty() && !l.source.archive->frames &&
            !l.source.archive->size && !l.source.archive->start_time_ms && !l.source.archive->width &&
            !l.source.archive->height && !l.source.generator->scanner &&
            l.source.generator->parameters_sha256.empty() && l.source.generator->roster_sha256.empty(),
        "A source's members that are left out are read as left out");
    expect(
        l.home && !l.away && l.home->decided_by.empty() && !l.home->matched_numbers && !l.home->sweater_rgb &&
            l.home->discovered.size() == 1 && !l.home->discovered[0].looks && !l.home->discovered[0].segments &&
            !l.home->discovered[0].explained && l.home->replaced.empty() && l.home->never_read.empty(),
        "A report's members that are left out are read as left out");
    expect(
        l.players[0].role.empty() && !l.players[0].shifts[0].reads && !l.players[0].shifts[0].votes &&
            !l.players[0].shifts[0].posterior && !l.players[0].shifts[0].best_look &&
            !l.players[0].candidates[0].reads && !l.players[0].candidates[0].posterior && !l.unnamed[1].reads &&
            l.unnamed[1].side.empty() && !l.unnamed[1].empty_places && l.unnamed[0].number.empty() &&
            l.off_roster[0].side.empty(),
        "A player's and a row's members that are left out are read as left out");
  }
  // An imported list names no run, and reads back as naming none.
  const auto small = ParseShiftList(Printed(Small()));
  expect(
      small.ok() && small->source.database.empty() && small->source.run_id.empty() &&
          small->source.started_utc.empty() && !small->source.sample_count && !small->source.archive &&
          !small->source.evidence && !small->source.generator && small->play_source.empty() && small->periods.empty() &&
          small->players[0].role.empty() && small->players[0].candidates.empty() && small->unnamed.empty() &&
          small->off_roster.empty() && small->warnings.empty() && !small->clock.origin_ns &&
          small->clock.origin_source.empty(),
      "The smallest list reads back with nothing made up");
  // A clock that states a frame rate and no origin.
  ShiftList rated = Small();
  rated.clock.frame_rate = std::pair<int64_t, int64_t>{60000, 1001};
  const auto rated_read = ParseShiftList(Printed(rated));
  expect(
      rated_read.ok() && rated_read->clock.origin_source.empty() && !rated_read->clock.origin_ns &&
          rated_read->clock.frame_rate == std::pair<int64_t, int64_t>{60000, 1001},
      "A clock without an origin reads back without one: " + Said(rated_read.status()));

  // A report is written for the side that has one, and for no other.
  for (const bool home : {true, false}) {
    ShiftList one = Whole();
    (home ? one.away : one.home).reset();
    const std::string text = Printed(one);
    expect(
        (text.find("\"home\" : {") != std::string::npos) == home &&
            (text.find("\"away\" : {") != std::string::npos) == !home &&
            text.find("\"teams\" : {") != std::string::npos,
        "One side's report is written under its side");
    const auto back = ParseShiftList(text);
    expect(
        back.ok() && back->home.has_value() == home && back->away.has_value() == !home,
        "One side's report is read as that side's");
  }
  ShiftList neither = Whole();
  neither.home.reset();
  neither.away.reset();
  expect(Printed(neither).find("\"teams\"") == std::string::npos, "A list without a report writes no teams");

  // Sixty-five players of the home side are one too many, as of the away side.
  ShiftList crowd = Small();
  crowd.players.clear();
  for (int i = 0; i < 64; ++i)
    crowd.players.push_back(Player{"home", std::to_string(i)});
  crowd.players[0].shifts = {Shift{5000, 65000}};
  expect(ValidateShiftList(crowd).ok(), "Sixty-four players of the home side: " + Said(ValidateShiftList(crowd)));
  crowd.players.push_back(Player{"home", "u1"});
  expect(
      Said(ValidateShiftList(crowd)) == "INVALID_ARGUMENT: players holds more than 64 players of one side",
      "Sixty-five players of the home side: " + Said(ValidateShiftList(crowd)));
  // A game id is counted in bytes: 128 characters of two bytes each are one byte too many.
  ShiftList named = Small();
  named.game_id.clear();
  for (int i = 0; i < 127; ++i)
    named.game_id += "\xc3\xa9";
  named.game_id += "g";
  expect(ValidateShiftList(named).ok(), "A game id of 255 bytes in 128 characters");
  named.game_id += "g";
  expect(
      Said(ValidateShiftList(named)) == "INVALID_ARGUMENT: game_id must be the game's id: a line of at most 255 bytes",
      "A game id of 256 bytes in 129 characters");
  for (const std::string bad : {"ua", "u:", "u/", "u ", "/1", "1/", ":1", "1:"})
    expect(!IsPlayerNumber(bad), "No player's number: [" + bad + "]");
}

// The edge of each rule from both sides: what stands at it is kept, written and read back the same, and what
// stands one past it is refused by the member's name.
void Edges() {
  const int64_t count = int64_t{1} << 40;
  const int64_t day_ns = int64_t{86400000} * 1000000;
  const std::string e_acute = "\xc3\xa9"; // one character in two bytes
  const auto times = [](const std::string& text, size_t count) {
    std::string all;
    for (size_t i = 0; i < count; ++i)
      all += text;
    return all;
  };
  const std::string hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  struct Kept {
    std::string what;
    std::function<void(ShiftList&)> change;
  };
  const std::vector<Kept> kept = {
      {"a game id of 255 bytes", [](ShiftList& l) { l.game_id = std::string(255, 'g'); }},
      {"the other bounds", [](ShiftList& l) { l.bounds = "clip"; }},
      {"an origin of zero", [](ShiftList& l) { l.clock.origin_ns = 0; }},
      {"an origin a day in", [&](ShiftList& l) { l.clock.origin_ns = day_ns; }},
      {"an origin source of 64 bytes", [](ShiftList& l) { l.clock.origin_source = std::string(64, 'a'); }},
      {"an origin source of every kind of character", [](ShiftList& l) { l.clock.origin_source = "az09._-z"; }},
      {"a frame rate of one over one", [](ShiftList& l) { l.clock.frame_rate = std::pair<int64_t, int64_t>{1, 1}; }},
      {"the largest frame rate",
       [](ShiftList& l) { l.clock.frame_rate = std::pair<int64_t, int64_t>{1000000, 1000000}; }},
      {"offsets at their ends",
       [&](ShiftList& l) {
         l.clock.left_offset_ns = day_ns;
         l.clock.right_offset_ns = 0;
       }},
      {"a start written as a time's text of 64 bytes",
       [](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Text(std::string(64, '0'))); }},
      {"a start written as a real number",
       [](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Real(1.5)); }},
      {"64 starts",
       [](ShiftList& l) {
         for (int i = 0; i < 63; ++i)
           l.clock.input_start_times.Set("CH" + std::to_string(i) + ".MP4", json::Node::Text("00:01:42"));
       }},
      {"eight first chapters", [](ShiftList& l) { l.clock.first_chapters.assign(8, "CH010001.MP4"); }},
      {"file names at their edges",
       [](ShiftList& l) { l.clock.first_chapters = {"x", "...", ".hidden", std::string(255, 'f'), "a b~", "\x20"}; }},
      {"a run's identifier of every kind of character", [](ShiftList& l) { l.source.run_id = "AZaz09._-"; }},
      {"a run's identifier of 64 bytes", [](ShiftList& l) { l.source.run_id = std::string(64, 'Z'); }},
      {"a run that states no start", [](ShiftList& l) { l.source.started_utc = ""; }},
      {"a run's start of 32 characters", [](ShiftList& l) { l.source.started_utc = std::string(32, '2'); }},
      {"a run without a sample", [](ShiftList& l) { l.source.sample_count = 0; }},
      {"the largest count of samples", [&](ShiftList& l) { l.source.sample_count = count; }},
      {"an archive whose name spells no route", [](ShiftList& l) { l.source.archive->route = ""; }},
      {"a route of 32 bytes", [](ShiftList& l) { l.source.archive->route = std::string(32, 'r'); }},
      {"an archive tied by a receipt", [](ShiftList& l) { l.source.archive->pairing = "receipt"; }},
      {"an archive a person asserted", [](ShiftList& l) { l.source.archive->pairing = "asserted"; }},
      {"an archive that is tied to no run", [](ShiftList& l) { l.source.archive->pairing = ""; }},
      {"an archive at its smallest",
       [](ShiftList& l) {
         l.source.archive->frames = 0;
         l.source.archive->size = 0;
         l.source.archive->start_time_ms = 0;
         l.source.archive->width = 1;
         l.source.archive->height = 1;
       }},
      {"an archive at its largest",
       [&](ShiftList& l) {
         l.source.archive->frames = count;
         l.source.archive->size = int64_t{1} << 53;
         l.source.archive->start_time_ms = 86400000;
         l.source.archive->width = 65536;
         l.source.archive->height = 65536;
       }},
      {"evidence without a look", [](ShiftList& l) { l.source.evidence->looks = 0; }},
      {"evidence of the most looks", [&](ShiftList& l) { l.source.evidence->looks = count; }},
      {"a hash of every hexadecimal digit", [&](ShiftList& l) { l.source.evidence->sha256 = hash; }},
      {"a revision of 128 characters in 256 bytes",
       [&](ShiftList& l) { l.source.generator->revision = times(e_acute, 128); }},
      {"a generator without its optional members",
       [](ShiftList& l) {
         l.source.generator->scanner.reset();
         l.source.generator->parameters_sha256 = "";
         l.source.generator->roster_sha256 = "";
       }},
      {"the first scanner", [](ShiftList& l) { l.source.generator->scanner = 0; }},
      {"a side told apart in 256 characters", [&](ShiftList& l) { l.home->decided_by = times(e_acute, 256); }},
      {"a side that does not say how it was told apart", [](ShiftList& l) { l.home->decided_by = ""; }},
      {"no number matched", [](ShiftList& l) { l.home->matched_numbers = 0; }},
      {"128 numbers matched", [](ShiftList& l) { l.home->matched_numbers = 128; }},
      {"a black sweater", [](ShiftList& l) { l.home->sweater_rgb = std::array<int64_t, 3>{0, 0, 0}; }},
      {"a white sweater", [](ShiftList& l) { l.home->sweater_rgb = std::array<int64_t, 3>{255, 255, 255}; }},
      {"128 discovered numbers", [](ShiftList& l) { l.home->discovered.assign(128, DiscoveredNumber{"u9"}); }},
      {"a discovered number at its edges",
       [&](ShiftList& l) {
         l.home->discovered = {DiscoveredNumber{"0", 0, 0, 0.0}, DiscoveredNumber{"99", count, count, 1.0}};
       }},
      {"128 numbers replaced and never read",
       [](ShiftList& l) {
         l.home->replaced.assign(128, "7");
         l.home->never_read.assign(128, "u1");
       }},
      {"a play source of 32 bytes", [](ShiftList& l) { l.play_source = std::string(32, 'p'); }},
      {"the first and the last period number",
       [](ShiftList& l) {
         l.periods[0].number = 1;
         l.periods[1].number = 99;
       }},
      {"a period that begins where the one before ends", [](ShiftList& l) { l.periods[1].start_ms = 1334000; }},
      {"play that begins where the stretch before ends", [](ShiftList& l) { (*l.play)[1].start_ms = 402500; }},
      {"play from the first millisecond to the last of a day",
       [](ShiftList& l) {
         (*l.play)[0].start_ms = 0;
         (*l.play)[1].end_ms = 86400000;
       }},
      {"periods over a whole day",
       [](ShiftList& l) {
         l.periods[0].start_ms = 0;
         l.periods[1].end_ms = 86400000;
       }},
      {"a player without a role", [](ShiftList& l) { l.players[0].role = ""; }},
      {"a shift from the first millisecond", [](ShiftList& l) { l.players[2].shifts[0].start_ms = 0; }},
      {"a shift to the last millisecond of a day", [](ShiftList& l) { l.players[2].shifts[0].end_ms = 86400000; }},
      {"a shift of one millisecond",
       [](ShiftList& l) {
         l.players[2].shifts[0].start_ms = 86399999;
         l.players[2].shifts[0].end_ms = 86400000;
       }},
      {"two shifts that begin together", [](ShiftList& l) { l.players[0].shifts[1].start_ms = 812500; }},
      {"a shift nobody is sure of", [](ShiftList& l) { l.players[0].shifts[0].confidence = 0; }},
      {"a shift that is certain", [](ShiftList& l) { l.players[0].shifts[0].confidence = 1; }},
      {"a shift's counts at their ends",
       [&](ShiftList& l) {
         l.players[0].shifts[0].reads = count;
         l.players[0].shifts[0].votes = 16;
         l.players[0].shifts[0].posterior = 1;
         l.players[0].shifts[1].reads = 0;
         l.players[0].shifts[1].votes = 0;
         l.players[0].shifts[1].posterior = 0;
       }},
      {"a look at its shift's first millisecond",
       [](ShiftList& l) { l.players[0].shifts[0].best_look->time_ms = 812500; }},
      {"a look at its shift's last millisecond",
       [](ShiftList& l) { l.players[0].shifts[0].best_look->time_ms = 870999; }},
      {"a look of the first sample", [](ShiftList& l) { l.players[0].shifts[0].best_look->sample_id = 1; }},
      {"a look of the last sample", [&](ShiftList& l) { l.players[0].shifts[0].best_look->sample_id = count; }},
      {"boxes at their smallest",
       [](ShiftList& l) {
         l.players[0].shifts[0].best_look->box = {-1000000, -1000000, 1, 1};
         l.players[0].shifts[0].best_look->archive_box = {-1000000, -1000000, 1, 1};
       }},
      {"boxes at their largest",
       [](ShiftList& l) {
         l.players[0].shifts[0].best_look->box = {1000000, 1000000, 1000000, 1000000};
         l.players[0].shifts[0].best_look->archive_box = {1000000, 1000000, 1000000, 1000000};
       }},
      {"a read of one digit", [](ShiftList& l) { l.players[0].shifts[0].best_look->text = "0"; }},
      {"a read of two digits", [](ShiftList& l) { l.players[0].shifts[0].best_look->text = "99"; }},
      {"a look nobody is sure of", [](ShiftList& l) { l.players[0].shifts[0].best_look->confidence = 0; }},
      {"a look that is certain", [](ShiftList& l) { l.players[0].shifts[0].best_look->confidence = 1; }},
      {"two candidates that begin together",
       [](ShiftList& l) { l.players[0].candidates.push_back(Candidate{900000, 905000, "paths", 0.3}); }},
      {"a decoder's name of 32 bytes", [](ShiftList& l) { l.players[0].candidates[0].decoder = std::string(32, 'd'); }},
      {"a candidate at its ends",
       [&](ShiftList& l) {
         l.players[0].candidates[0] = Candidate{0, 86400000, "a0._-", 0.0, count, 1.0};
         l.players[0].candidates.push_back(Candidate{0, 1, "b", 1.0, 0, 0.0});
       }},
      {"one empty place and nine",
       [](ShiftList& l) {
         l.unnamed[0].empty_places = 1;
         l.unnamed[1].empty_places = 9;
       }},
      {"unnamed time at its ends",
       [&](ShiftList& l) {
         l.unnamed[0].start_ms = 0;
         l.unnamed[0].end_ms = 86400000;
         l.unnamed[0].reads = 0;
         l.unnamed[1].reads = count;
       }},
      {"an unnamed row of the other side", [](ShiftList& l) { l.unnamed[0].side = "away"; }},
      {"a number on no roster read never and read most",
       [&](ShiftList& l) {
         l.off_roster[0].reads = 0;
         l.off_roster[1].reads = count;
         l.off_roster[1].side = "home";
       }},
      {"a warning of 256 characters in 512 bytes", [&](ShiftList& l) { l.warnings[0] = times(e_acute, 256); }},
      {"64 warnings", [](ShiftList& l) { l.warnings.assign(64, "w"); }},
  };
  for (const Kept& row : kept) {
    ShiftList list = Whole();
    row.change(list);
    const absl::Status status = ValidateShiftList(list);
    expect(status.ok(), "At a rule's edge and kept: " + row.what + ": " + Said(status));
    const auto text = PrintShiftList(list);
    const auto read = text.ok() ? ParseShiftList(*text) : absl::StatusOr<ShiftList>(text.status());
    expect(
        read.ok() && Printed(*read) == *text,
        "At a rule's edge, written and read back the same: " + row.what + ": " + Said(read.status()));
  }

  const std::string file = "must be a file's name without a path";
  const std::string identifier = "source.run_id must be the run's identifier";
  const std::string origin = "clock.origin_source must name where the origin was read";
  const std::string stamp = "created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ";
  const std::string starts = "clock.input_start_times must give each start as a number or as a time's text";
  const std::string look = "players[0].shifts[0].best_look";
  const std::string digits = look + ".text must be the one or two digits that were read";
  const std::vector<Broken> past = {
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03:12:45Zx"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "x026-12-29T03:12:45Z"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03:12:45z"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03:12:45"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026/12/29T03:12:45Z"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026-12-29T03.12.45Z"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026-12-2:T03:12:45Z"; }, stamp},
      {[](ShiftList& l) { l.created_utc = "2026-12-2/T03:12:45Z"; }, stamp},
      {[](ShiftList& l) { l.game_id = "game\x7f"; }, "game_id must be the game's id: a line of at most 255 bytes"},
      {[](ShiftList& l) { l.game_id = "game\x1f"; }, "game_id must be the game's id: a line of at most 255 bytes"},
      {[](ShiftList& l) { l.clock.origin_source = "launch{"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "launch`"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "1launch"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "-launch"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = ".launch"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "launch/x"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "launch:x"; }, origin},
      {[](ShiftList& l) { l.clock.origin_source = "launcH"; }, origin},
      {[](ShiftList& l) { l.clock.origin_ns = int64_t{86400000} * 1000000 + 1; },
       "clock.origin_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.frame_rate->first = 1000001; },
       "clock.frame_rate[0] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.clock.frame_rate->second = 0; },
       "clock.frame_rate[1] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.clock.left_offset_ns = int64_t{86400000} * 1000000 + 1; },
       "clock.left_offset_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) { l.clock.right_offset_ns = -1; },
       "clock.right_offset_ns must be a whole number from 0 to 86400000000000"},
      {[](ShiftList& l) {
         l.clock.input_start_times = json::Node::Object();
         l.clock.input_start_times.Set("a/b.MP4", json::Node::Whole(1));
       },
       "clock.input_start_times must name each start by its chapter's file name"},
      {[](ShiftList& l) {
         l.clock.input_start_times.Set("CH010001.MP4", json::Node::Real(std::numeric_limits<double>::infinity()));
       },
       starts},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Text(std::string(65, '0'))); },
       starts},
      {[](ShiftList& l) { l.clock.input_start_times.Set("CH010001.MP4", json::Node::Array()); }, starts},
      {[](ShiftList& l) { l.clock.first_chapters[0] = "."; }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = ".."; }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = "CH\x01.MP4"; }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = "CH\x1f.MP4"; }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = "CH\x7f.MP4"; }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.clock.first_chapters[0] = std::string(256, 'f'); }, "clock.first_chapters[0] " + file},
      {[](ShiftList& l) { l.source.run_id = "run["; }, identifier},
      {[](ShiftList& l) { l.source.run_id = "run@"; }, identifier},
      {[](ShiftList& l) { l.source.run_id = "run`"; }, identifier},
      {[](ShiftList& l) { l.source.run_id = "run{"; }, identifier},
      {[](ShiftList& l) { l.source.run_id = "run/1"; }, identifier},
      {[](ShiftList& l) { l.source.run_id = "run:1"; }, identifier},
      {[](ShiftList& l) { l.source.started_utc = "2026\n"; }, "source.started_utc must be a time's text"},
      {[](ShiftList& l) { l.source.sample_count = (int64_t{1} << 40) + 1; },
       "source.sample_count must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.source.archive->route = std::string(33, 'r'); },
       "source.archive.route must be a route as an archive's name spells it"},
      {[](ShiftList& l) { l.source.archive->frames = (int64_t{1} << 40) + 1; },
       "source.archive.frames must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.source.archive->size = (int64_t{1} << 53) + 1; },
       "source.archive.size must be a whole number from 0 to 9007199254740992"},
      {[](ShiftList& l) { l.source.archive->start_time_ms = -1; },
       "source.archive.start_time_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.source.archive->width = 65537; },
       "source.archive.width must be a whole number from 1 to 65536"},
      {[](ShiftList& l) { l.source.archive->height = 0; },
       "source.archive.height must be a whole number from 1 to 65536"},
      {[](ShiftList& l) { l.source.evidence->looks = (int64_t{1} << 40) + 1; },
       "source.evidence.looks must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(65, 'a'); },
       "source.evidence.sha256 must be a SHA-256 as 64 hexadecimal digits"},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(63, 'a') + "/"; },
       "source.evidence.sha256 must be a SHA-256 as 64 hexadecimal digits"},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(63, 'a') + ":"; },
       "source.evidence.sha256 must be a SHA-256 as 64 hexadecimal digits"},
      {[](ShiftList& l) { l.source.evidence->sha256 = std::string(63, 'a') + "`"; },
       "source.evidence.sha256 must be a SHA-256 as 64 hexadecimal digits"},
      {[&](ShiftList& l) { l.source.generator->revision = times(e_acute, 129); },
       "source.generator.revision must be a line of at most 128 characters"},
      {[](ShiftList& l) { l.source.generator->scanner = (int64_t{1} << 40) + 1; },
       "source.generator.scanner must be a whole number from 0 to 1099511627776"},
      {[&](ShiftList& l) { l.home->decided_by = times(e_acute, 257); },
       "teams.home.decided_by must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.home->matched_numbers = -1; },
       "teams.home.matched_numbers must be a whole number from 0 to 128"},
      {[](ShiftList& l) { (*l.home->sweater_rgb)[1] = 256; },
       "teams.home.sweater_rgb[1] must be a whole number from 0 to 255"},
      {[](ShiftList& l) { (*l.home->sweater_rgb)[1] = -1; },
       "teams.home.sweater_rgb[1] must be a whole number from 0 to 255"},
      {[](ShiftList& l) { l.home->discovered[0].looks = (int64_t{1} << 40) + 1; },
       "teams.home.discovered[0].looks must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.home->discovered[0].segments = (int64_t{1} << 40) + 1; },
       "teams.home.discovered[0].segments must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.home->discovered[0].explained = -0.5; },
       "teams.home.discovered[0].explained must be a number from 0 to 1"},
      {[](ShiftList& l) { l.home->discovered.push_back(DiscoveredNumber{"x"}); },
       "teams.home.discovered[1].number must be a player's number: one or two digits, or u1 to u9"},
      {[](ShiftList& l) { l.home->replaced = {"seven"}; },
       "teams.home.replaced[0] must be a player's number: one or two digits, or u1 to u9"},
      {[](ShiftList& l) { l.home->never_read = {"7", "seven"}; },
       "teams.home.never_read[1] must be a player's number: one or two digits, or u1 to u9"},
      {[](ShiftList& l) { l.play_source = std::string(33, 'p'); },
       "play_source must name where the play and the periods come from"},
      {[](ShiftList& l) { l.periods[1].end_ms = 86400001; },
       "periods[1].end_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.periods[1].number = 2, l.periods[0].number = 2; },
       "periods[1].number must be above the period's before it"},
      {[](ShiftList& l) { (*l.play)[0].end_ms = 86400001; }, "play[0][1] must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { (*l.play)[1].start_ms = -1; }, "play[1][0] must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { (*l.play)[1].end_ms = 431000; }, "play[1][1] must be after play[1][0]"},
      {[](ShiftList& l) { l.players[0].shifts[0].start_ms = 86400001; },
       "players[0].shifts[0].start_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.players[0].shifts[0].end_ms = -1; },
       "players[0].shifts[0].end_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.players[0].shifts[0].reads = (int64_t{1} << 40) + 1; },
       "players[0].shifts[0].reads must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.players[0].shifts[0].votes = -0.5; },
       "players[0].shifts[0].votes must be a number from 0 to 16"},
      {[](ShiftList& l) { l.players[0].shifts[0].posterior = -0.5; },
       "players[0].shifts[0].posterior must be a number from 0 to 1"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->sample_id = (int64_t{1} << 40) + 1; },
       look + ".sample_id must be a whole number from 1 to 1099511627776"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->box[0] = 1000001; },
       look + ".box[0] must be a whole number from -1000000 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->box[1] = -1000001; },
       look + ".box[1] must be a whole number from -1000000 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->box[2] = 1000001; },
       look + ".box[2] must be a whole number from 1 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->box[3] = 1000001; },
       look + ".box[3] must be a whole number from 1 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->box[3] = 0; },
       look + ".box[3] must be a whole number from 1 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->archive_box[0] = -1000001; },
       look + ".archive_box[0] must be a whole number from -1000000 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->archive_box[1] = 1000001; },
       look + ".archive_box[1] must be a whole number from -1000000 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->archive_box[2] = 0; },
       look + ".archive_box[2] must be a whole number from 1 to 1000000"},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->archive_box[2] = 1000001; },
       look + ".archive_box[2] must be a whole number from 1 to 1000000"},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = "1a"; }, digits},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = "a1"; }, digits},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = "1/"; }, digits},
      {[](ShiftList& l) { l.players[0].shifts[0].best_look->text = ":1"; }, digits},
      {[&](ShiftList& l) { l.players[0].shifts[0].best_look->confidence = -0.5; },
       look + ".confidence must be a number from 0 to 1"},
      {[](ShiftList& l) { l.players[0].candidates[0].start_ms = -1; },
       "players[0].candidates[0].start_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.players[0].candidates[0].end_ms = 86400001; },
       "players[0].candidates[0].end_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.players[0].candidates[0].decoder = std::string(33, 'd'); },
       "players[0].candidates[0].decoder must name the decoder that showed it"},
      {[](ShiftList& l) { l.players[0].candidates[0].confidence = -0.5; },
       "players[0].candidates[0].confidence must be a number from 0 to 1"},
      {[](ShiftList& l) { l.players[0].candidates[0].reads = (int64_t{1} << 40) + 1; },
       "players[0].candidates[0].reads must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.players[0].candidates[0].posterior = 1.5; },
       "players[0].candidates[0].posterior must be a number from 0 to 1"},
      {[](ShiftList& l) { l.unnamed[0].start_ms = -1; },
       "unnamed[0].start_ms must be a whole number from 0 to 86400000"},
      {[](ShiftList& l) { l.unnamed[1].reads = (int64_t{1} << 40) + 1; },
       "unnamed[1].reads must be a whole number from 0 to 1099511627776"},
      {[](ShiftList& l) { l.off_roster[1].reads = (int64_t{1} << 40) + 1; },
       "off_roster[1].reads must be a whole number from 0 to 1099511627776"},
      {[&](ShiftList& l) { l.warnings[0] = times(e_acute, 257); },
       "warnings[0] must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.warnings[0] = "a\x7f"; }, "warnings[0] must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.warnings[0] = "a\x1f"; }, "warnings[0] must be a line of at most 256 characters"},
      {[](ShiftList& l) { l.warnings.push_back(""); }, "warnings[1] must be a line of at most 256 characters"},
  };
  for (const Broken& row : past) {
    ShiftList list = Whole();
    row.change(list);
    const absl::Status status = ValidateShiftList(list);
    expect(
        status.code() == absl::StatusCode::kInvalidArgument && status.message() == row.said,
        "One past a rule's edge must be named: " + row.said + ", not " + Said(status));
  }
  // An imported list's own two members at their edges.
  ShiftList imported = Small();
  imported.source.format = std::string(32, 'f');
  expect(ValidateShiftList(imported).ok(), "A format's name of 32 bytes");
  imported.source.format = std::string(33, 'f');
  expect(
      Said(ValidateShiftList(imported)) == "INVALID_ARGUMENT: source.format must name the format that was imported",
      "A format's name of 33 bytes");
}

// A list that is written is a list its reader takes, whatever bytes a game's id or an archive's name holds: a
// directory's name and a command line are bytes, and a reader of JSON takes UTF-8 alone. So the rules and the
// reader have to draw one line. Every text of up to three bytes over the bytes at which UTF-8 changes its
// rule, and the texts of four bytes around the edges of a character of four, is put where a line stands
// (`game_id`) and where a file's name stands (`source.archive.name`): a text the rules take is written and
// read back as it was, and a text they refuse is one the reader refuses where it stands in a document by hand.
void Utf8() {
  // An ASCII letter, the ends of each range of a byte that continues a character, and the first bytes at which
  // the bytes that may follow change.
  const std::string edges = "A\x80\x8f\x90\x9f\xa0\xbf\xc0\xc1\xc2\xdf\xe0\xe1\xec\xed\xee\xef\xf0\xf1\xf3\xf4\xf5\xff";
  std::vector<std::string> texts;
  for (const char first : edges) {
    texts.push_back(std::string{first});
    for (const char second : edges) {
      texts.push_back(std::string{first, second});
      for (const char third : edges)
        texts.push_back(std::string{first, second, third});
    }
  }
  for (const char first : std::string("\xf0\xf1\xf3\xf4\xf5\xf7\xf8"))
    for (const char second : std::string("A\x80\x8f\x90\x9f\xa0\xbf\xc0"))
      for (const char third : std::string("A\x80\xbf\xc0"))
        for (const char fourth : std::string("A\x80\xbf\xc0"))
          texts.push_back(std::string{first, second, third, fourth});

  ShiftList base = Small();
  base.game_id = "GAMEID";
  ArchiveRecord archive;
  archive.name = "ARCHIVE";
  base.source.archive = archive;
  const std::string printed = Printed(base);
  size_t taken = 0, refused = 0, apart = 0, altered = 0, unnamed = 0;
  std::string first_apart;
  for (const bool file : {false, true}) {
    const std::string member = file ? "source.archive.name" : "game_id";
    const std::string placeholder = file ? "\"ARCHIVE\"" : "\"GAMEID\"";
    for (const std::string& text : texts) {
      ShiftList list = base;
      (file ? list.source.archive->name : list.game_id) = text;
      const absl::Status rules = ValidateShiftList(list);
      // The same bytes in a document nobody's rules looked at: what a reader would be handed.
      std::string by_hand = printed;
      by_hand.replace(by_hand.find(placeholder), placeholder.size(), "\"" + text + "\"");
      const auto read = ParseShiftList(by_hand);
      if (rules.ok() != read.ok()) {
        if (apart++ == 0) {
          for (const char byte : text)
            first_apart += " " + std::to_string(static_cast<unsigned char>(byte));
          first_apart = member + " of the bytes" + first_apart + ": the rules say " + Said(rules) +
              ", the reader says " + Said(read.status());
        }
        continue;
      }
      if (rules.ok()) {
        ++taken;
        const auto again = ParseShiftList(Printed(list));
        altered += !again.ok() || (file ? again->source.archive->name : again->game_id) != text;
      } else {
        ++refused;
        const std::string said = Said(read.status());
        const std::string not_utf8 = ": a string is not UTF-8 here";
        unnamed += Said(rules) != "INVALID_ARGUMENT: " + member + " must be UTF-8" ||
            said.rfind("DATA_LOSS: is not JSON: byte ", 0) != 0 || said.size() < not_utf8.size() ||
            said.compare(said.size() - not_utf8.size(), not_utf8.size(), not_utf8) != 0;
      }
    }
  }
  expect(
      apart == 0,
      "The rules and the reader take the same texts: " + std::to_string(apart) + " apart, first " + first_apart);
  expect(altered == 0, "A text the rules take reads back as it was written: " + std::to_string(altered) + " do not");
  expect(
      unnamed == 0,
      "A text that is not UTF-8 is refused as that, by its member and by the reader: " + std::to_string(unnamed) +
          " are refused in other words");
  // Counted by a UTF-8 decoder of another make (Python's, strict): 291 of the 13,615 texts are UTF-8.
  expect(
      texts.size() == 13615 && taken == 2 * 291 && refused == 2 * (texts.size() - 291),
      "Of " + std::to_string(texts.size()) + " texts in two places, " + std::to_string(taken) + " are taken and " +
          std::to_string(refused) + " refused");
}

// The bytes the process holds of the C library's allocator; 0 where the library does not say, and under a tool
// that puts its own allocator in the library's place.
size_t HeldBytes() {
#ifdef SHIFT_DOCUMENTS_TEST_COUNTS_MEMORY
  return ::mallinfo2().uordblks;
#else
  return 0;
#endif
}

void GivesBack() {
  // A parse, a node and its copies, a list of names, a print and a hash give back what they took: the same work
  // done thousands of times leaves the process holding what it held after the first two hundred rounds. A layer
  // that kept a node, a list of names, a parser, a printed text or a hash of each round would hold more with
  // every round.
  std::string text = "{";
  for (int i = 0; i < 12; ++i)
    text += "\"member-" + std::to_string(i) + "\": [" + std::to_string(i) +
        ", 0.5, \"a made-up text\", true, null, {\"k\": 1}], ";
  text += "\"last\": {}}";
  size_t seen = 0;
  const auto round = [&] {
    const auto parsed = json::Parse(text);
    if (!parsed.ok())
      return;
    const json::Node copy = *parsed;
    json::Node moved = copy;
    const json::Node taken = std::move(moved);
    for (const std::string& name : taken.Names())
      seen += taken.Member(name).Size() + taken.Member(name).Element(2).text().size();
    json::Node list = json::Node::Array();
    list.Add(json::Node::Text("a made-up text"));
    list.Add(json::Node::Whole(5));
    list.Add(json::Node::Real(0.5));
    list.Add(json::Node::Truth(true));
    json::Node made = json::Node::Object();
    made.Set("list", list);
    made.Set("again", list);
    made.Remove("again");
    seen += json::Print(made).size() + json::Print(taken).size() + json::Sha256Hex(text).size();
    absl::Status fault;
    json::Fields fields(taken, "", &fault);
    seen += fields.Array("member-3", 8).Size() + fields.Object("last").Names().size() + (fault.ok() ? 1 : 0);
  };
  round();
  const size_t a_round = seen;
  const int warming = 200, counted = 5000;
  for (int i = 1; i < warming; ++i)
    round();
  const size_t before = HeldBytes();
  for (int i = 0; i < counted; ++i)
    round();
  const long long more = static_cast<long long>(HeldBytes()) - static_cast<long long>(before);
  expect(
      a_round > 1000 && seen == a_round * static_cast<size_t>(warming + counted),
      "Every round reads and prints the same: " + std::to_string(a_round) + " a round, " + std::to_string(seen) +
          " in all");
  expect(
      more <= 65536,
      "The JSON layer gives back what it takes: " + std::to_string(more) + " bytes more are held after " +
          std::to_string(counted) + " rounds");
}
} // namespace

// A candidate that has reads keeps the surest of them, as a shift does: the member is written, read and held
// to a look's rules, with the candidate's span in the place of a shift's.
void CandidateLooks() {
  ShiftList list = Whole();
  Candidate read{1200000, 1212000, "paths", 0.41, 3, 0.6};
  read.best_look = Look{1203417, 54090, {5000, 2100, 180, 400}, {1300, 760, 93, 206}, "17", 0.97};
  list.players[0].candidates.push_back(read);
  expect(
      ValidateShiftList(list).ok(), "A candidate with a look keeps a list's rules: " + Said(ValidateShiftList(list)));
  const std::string text = Printed(list);
  const std::string member =
      "          \"decoder\" : \"paths\",\n"
      "          \"confidence\" : 0.40999999999999998,\n"
      "          \"reads\" : 3,\n"
      "          \"posterior\" : 0.59999999999999998,\n"
      "          \"best_look\" : {\n"
      "            \"time_ms\" : 1203417,\n"
      "            \"sample_id\" : 54090,\n"
      "            \"box\" : [\n"
      "              5000,\n"
      "              2100,\n"
      "              180,\n"
      "              400\n"
      "            ],\n"
      "            \"archive_box\" : [\n"
      "              1300,\n"
      "              760,\n"
      "              93,\n"
      "              206\n"
      "            ],\n"
      "            \"text\" : \"17\",\n"
      "            \"confidence\" : 0.96999999999999997\n"
      "          }\n"
      "        }\n"
      "      ]\n";
  expect(text.find(member) != std::string::npos, "A candidate's look is written after its posterior:\n" + text);
  // The candidate before it has no read, and gains no member.
  expect(
      text.find("\"posterior\" : 0.77500000000000002\n        },") != std::string::npos,
      "A candidate without a look is written as it was");
  const auto again = ParseShiftList(text);
  expect(again.ok(), "A list with a candidate's look is read: " + Said(again.status()));
  if (again.ok()) {
    const std::vector<Candidate>& candidates = again->players[0].candidates;
    expect(
        candidates.size() == 2 && !candidates[0].best_look && candidates[1].best_look &&
            candidates[1].best_look->time_ms == 1203417 && candidates[1].best_look->sample_id == 54090 &&
            candidates[1].best_look->box == std::array<int64_t, 4>{5000, 2100, 180, 400} &&
            candidates[1].best_look->archive_box == std::array<int64_t, 4>{1300, 760, 93, 206} &&
            candidates[1].best_look->text == "17" && candidates[1].best_look->confidence == 0.97,
        "A candidate's look is read member by member");
    expect(Printed(*again) == text, "And written again as it was");
  }
  // The rules are a shift's look's, held to the candidate's own span.
  const std::string share = "must be a number from 0 to 1";
  const std::vector<std::pair<std::function<void(Look&)>, std::string>> faults = {
      {[](Look& look) { look.time_ms = 1199999; }, "time_ms must be inside its candidate"},
      {[](Look& look) { look.time_ms = 1212000; }, "time_ms must be inside its candidate"},
      {[](Look& look) { look.sample_id = 0; }, "sample_id must be a whole number from 1 to 1099511627776"},
      {[](Look& look) { look.box[2] = 0; }, "box[2] must be a whole number from 1 to 1000000"},
      {[](Look& look) { look.archive_box[0] = 1000001; },
       "archive_box[0] must be a whole number from -1000000 to 1000000"},
      {[](Look& look) { look.text = "u1"; }, "text must be the one or two digits that were read"},
      {[](Look& look) { look.confidence = 1.5; }, "confidence " + share},
  };
  for (const auto& [break_it, fault] : faults) {
    ShiftList broken = list;
    break_it(*broken.players[0].candidates[1].best_look);
    expect(
        Said(ValidateShiftList(broken)) == "INVALID_ARGUMENT: players[0].candidates[1].best_look." + fault,
        "A candidate's look: " + fault + ": " + Said(ValidateShiftList(broken)));
  }
  // A look at the two ends of its candidate's span that it may have.
  for (const int64_t at : {int64_t{1200000}, int64_t{1211999}}) {
    ShiftList edge = list;
    edge.players[0].candidates[1].best_look->time_ms = at;
    expect(ValidateShiftList(edge).ok(), "A candidate's look at " + std::to_string(at) + " is inside its candidate");
  }
  // And a member that is no look is refused where it stands.
  const auto with = [&](const std::string& look) {
    std::string changed = text;
    const size_t at = changed.find("\"best_look\" : {", changed.find("\"decoder\" : \"paths\""));
    const size_t end = changed.find("          }\n", at) + 11;
    changed.replace(at, end - at, "\"best_look\" : " + look);
    return Said(ParseShiftList(changed).status());
  };
  expect(
      with("7") == "INVALID_ARGUMENT: players[0].candidates[1].best_look must be an object",
      "A candidate's look that is no object: " + with("7"));
  expect(
      with("{}") == "INVALID_ARGUMENT: players[0].candidates[1].best_look.time_ms is missing",
      "A candidate's look without its members: " + with("{}"));
}

int main() {
  // A read that does not end ends the test: the whole of it takes a second.
  ::alarm(60);
  const fs::path root = Scratch();
  Times();
  Json(root);
  Lists(root);
  Rules();
  Members();
  Edges();
  Utf8();
  GivesBack();
  CandidateLooks();
  fs::remove_all(root);
  return ok ? 0 : 1;
}
