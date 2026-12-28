#include "hstream/src/libs/common/RewrittenTime.h"

#include <iostream>
#include <map>
#include <string>

#include "src/libs/common/testdata/Yaml11FrameTimes.h"

namespace {
bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}
} // namespace

int main() {
  using hm::NoisyMilliseconds;
  using hm::RewrittenTimeSpelling;
  using namespace hm::testdata;
  bool ok = true;

  // Every number the library left is read as the spelling it replaced, and text is left alone.
  std::map<std::string, size_t> kinds, misread;
  for (const auto& row : kYaml11FrameTimes) {
    const std::string kind = row.kind;
    ++kinds[kind];
    const auto spelling = RewrittenTimeSpelling(row.left);
    if (kind == "unchanged" ? !spelling : spelling == row.written)
      continue;
    if (!misread[kind]++)
      std::cerr << "What the writer left of " << row.written << ", " << row.left << ", reads as "
                << spelling.value_or("no time") << " (" << kind << ")\n";
  }
  ok &= expect(misread.empty(), "Every number the writer left must read as the spelling it replaced");
  ok &= expect(
      kinds["noise"] >= 500 && kinds["seconds"] >= 100 && kinds["whole"] >= 20 && kinds["integer"] >= 20 &&
          kinds["unchanged"] >= 10,
      "The writer's data must hold every kind of rewritten time");

  // Every millisecond of one to ten minutes. The hash says that the arithmetic here gives the library's own
  // number for each of them; 32048 come back with float noise, and each is read as the time it was.
  const auto range = kYaml11FrameTimeRange;
  uint64_t digest = kYaml11DigestSeed;
  int64_t count = 0, noisy = 0, unread = 0;
  for (int64_t milliseconds = range.first; milliseconds < range.last; ++milliseconds) {
    const std::string written = Yaml11Written(milliseconds), left = Yaml11Seconds(milliseconds);
    digest = Yaml11Digest(digest, written, left);
    ++count;
    noisy += left.size() - left.find('.') - 1 > 3;
    if (RewrittenTimeSpelling(left) != written && !unread++)
      std::cerr << "What the writer leaves of " << written << ", " << left << ", reads as "
                << RewrittenTimeSpelling(left).value_or("no time") << '\n';
  }
  ok &= expect(
      range.first == 60000 && range.last == 600000 && count == range.count && digest == range.digest,
      "The test's arithmetic must give the library's number for every millisecond of one to ten minutes");
  ok &= expect(noisy == range.noisy && noisy == 32048, "32048 of those times must come back with float noise");
  ok &= expect(unread == 0, "Every millisecond of one to ten minutes must read back from the writer's number");

  // The bound itself: half a unit of the fifteenth digit, counted from the first digit of the seconds (from
  // the units digit below one second), on either side of the millisecond, and inclusive, for one to six digits
  // of seconds. One unit of the last decimal further is no millisecond.
  struct Bound {
    const char* seconds;
    const char* decimals;
    int64_t milliseconds; // -1: refused
  };
  for (const Bound& bound : {
           Bound{"61", "02900000000005", 61029},
           Bound{"61", "02900000000005000000", 61029},
           Bound{"61", "02900000000005000001", -1},
           Bound{"61", "02900000000006", -1},
           Bound{"61", "02899999999995", 61029},
           Bound{"61", "02899999999995000000", 61029},
           Bound{"61", "02899999999994999999", -1},
           Bound{"61", "02899999999994", -1},
           Bound{"5", "500000000000005", 5500},
           Bound{"5", "500000000000006", -1},
           Bound{"5", "499999999999995", 5500},
           Bound{"5", "499999999999994", -1},
           Bound{"0", "500000000000005", 500},
           Bound{"0", "500000000000006", -1},
           Bound{"00", "500000000000005", 500},
           // Below one second the digits are counted from the units digit: fifteen decimals.
           Bound{"0", "0290000000000049", 29},
           Bound{"0", "0290000000000051", -1},
           Bound{"061", "02900000000005", 61029},
           Bound{"061", "02900000000006", -1},
           Bound{"599", "9990000000005", 599999},
           Bound{"599", "9990000000006", -1},
           Bound{"3599", "999000000005", 3599999},
           Bound{"3599", "999000000006", -1},
           Bound{"86285", "98300000005", 86285983},
           Bound{"86285", "98300000006", -1},
           Bound{"123456", "7890000005", 123456789},
           Bound{"123456", "7890000006", -1},
           Bound{"59", "99999999999999", 60000},
           Bound{"61", "029", 61029},
           Bound{"61", "0285", -1},
           Bound{"61", "0295", -1},
           Bound{"62", "0990000001", -1},
           Bound{"1234567", "5", -1},
           Bound{"", "5", -1},
           Bound{"61", "", -1},
           Bound{"61", "029000000000050000000", -1},
           Bound{"6x", "029", -1},
           Bound{"61", "02x", -1},
       }) {
    const auto read = NoisyMilliseconds(bound.seconds, bound.decimals);
    ok &= expect(
        bound.milliseconds < 0 ? !read : read == bound.milliseconds,
        std::string("The number ") + bound.seconds + "." + bound.decimals + " must " +
            (bound.milliseconds < 0 ? "be no whole millisecond" : "be a whole millisecond with float noise"));
  }

  // The two forms a writer leaves, and nothing else.
  struct Spelling {
    const char* text;
    const char* spelling; // nullptr: no time a writer rewrote
  };
  for (const Spelling& form : {
           Spelling{"5.5", "00:00:05.500"},
           Spelling{"5.50", "00:00:05.500"},
           Spelling{"8.0", "00:00:08.000"},
           Spelling{"0.0", "00:00:00.000"},
           Spelling{"0.001", "00:00:00.001"},
           Spelling{"-2.5", "-00:00:02.500"},
           Spelling{"-0.0", "-00:00:00.000"},
           Spelling{"61.028999999999996", "00:01:01.029"},
           Spelling{"-61.028999999999996", "-00:01:01.029"},
           Spelling{"59.99999999999999", "00:01:00.000"},
           Spelling{"36000", "10:00:00"},
           Spelling{"36000.0", "10:00:00.000"},
           Spelling{"-36000", "-10:00:00"},
           Spelling{"86399", "23:59:59"},
           Spelling{"86399.999", "23:59:59.999"},
           Spelling{"5", nullptr},
           Spelling{"-1", nullptr},
           Spelling{"35999", nullptr},
           Spelling{"86400", nullptr},
           Spelling{"86400.0", nullptr},
           Spelling{"86399.9995", nullptr},
           Spelling{"86399.99999999999", nullptr},
           Spelling{"123456.7890000005", nullptr},
           Spelling{"05.5", nullptr},
           Spelling{"00.5", nullptr},
           Spelling{"036000", nullptr},
           Spelling{"5.", nullptr},
           Spelling{".5", nullptr},
           Spelling{"5.5555", nullptr},
           Spelling{"61.0285", nullptr},
           Spelling{"61.02900000000006", nullptr},
           Spelling{"61.029000000000050000000", nullptr},
           Spelling{"5e0", nullptr},
           Spelling{"5.5e0", nullptr},
           Spelling{"+5.5", nullptr},
           Spelling{"--5.5", nullptr},
           Spelling{"5.5 ", nullptr},
           Spelling{" 5.5", nullptr},
           Spelling{"5,5", nullptr},
           Spelling{"1_000.5", nullptr},
           Spelling{"0x10", nullptr},
           Spelling{"", nullptr},
           Spelling{"-", nullptr},
           Spelling{".", nullptr},
           Spelling{"nan", nullptr},
           Spelling{".inf", nullptr},
           Spelling{"00:00:05.500", nullptr},
           Spelling{"1:01.5", nullptr},
           Spelling{"10:00:00", nullptr},
       }) {
    const auto spelling = RewrittenTimeSpelling(form.text);
    ok &= expect(
        form.spelling ? spelling == form.spelling : !spelling,
        std::string("'") + form.text + "' must read as " + (form.spelling ? form.spelling : "no rewritten time") +
            ", not as " + spelling.value_or("none"));
  }
  return ok ? 0 : 1;
}
