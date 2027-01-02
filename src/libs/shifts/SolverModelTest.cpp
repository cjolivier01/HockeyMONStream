// Holds the shift solver's model file to the numbers that were measured, each written out here once more, and
// the reader of a model to its refusals: a member that is missing or is not what it has to be is named.
// usage: solver_model_test MODEL.json (the file the library embeds)
#include "hstream/src/libs/shifts/SolverModel.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace hm::shifts;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  // A test that is wrong all over says so once, and not in a file without end.
  if (++failures >= 200) {
    std::cerr << "200 expectations failed: the test stops here\n";
    std::exit(1);
  }
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  if (!value.ok()) {
    std::cerr << "FAILED: " << what << ": " << value.status().ToString() << '\n';
    std::exit(1);
  }
  return std::move(*value);
}
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() == code && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}

// The text with its first `from` replaced by `to`. The test stops when the text does not hold `from`.
std::string With(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  if (at == std::string::npos) {
    std::cerr << "FAILED: the model's text does not hold " << from << '\n';
    std::exit(1);
  }
  return text.replace(at, from.size(), to);
}

bool Same(const SolverAgeTable& table, const std::vector<std::array<double, 2>>& knots) {
  return table == knots;
}

void TheNumbers() {
  Expect(SolverModelIds() == std::vector<std::string>({"solver-v1"}), "This build holds one solver model");
  const SolverModel model = Take(LoadSolverModel("solver-v1"), "solver-v1 loads");
  Expect(model.id == "solver-v1", "The model knows its id");

  // Decoder T's read weights.
  Expect(model.paths.w2_pinned == (std::array<double, 2>{1.4, 2.8}), "The second reader's two-digit weights");
  Expect(model.paths.w2_stock == (std::array<double, 2>{3.0, 4.0}), "The stock reader's two-digit weights");
  Expect(model.paths.w2_agree == 0.5, "What both readers add together");

  // Decoder P's rates: three classes of number, eight marks, on the ice and off it.
  Expect(
      std::string(SolverNumberClassNames()[0]) == "two" && std::string(SolverNumberClassNames()[1]) == "ten" &&
          std::string(SolverNumberClassNames()[2]) == "one",
      "The classes of number, in the model's order");
  const char* marks[] = {"1,0", "1,1", "2,0", "2,1", "2,2", "3,0", "3,1", "3,2"};
  for (size_t m = 0; m < kSolverMarks; ++m)
    Expect(std::string(SolverMarkNames()[m]) == marks[m], std::string("Mark ") + marks[m] + " stands at its place");
  const double rates[kSolverNumberClasses][kSolverMarks][2] = {
      {{0.0127, 0.0032},
       {0.0109, 0.0009},
       {0.0035, 0.0002},
       {0.0051, 0.00009},
       {0.0046, 0.00005},
       {0.0021, 0.00005},
       {0.0037, 0.00005},
       {0.0252, 0.00025}},
      {{0.01, 0.01},
       {0.0105, 0.0061},
       {0.01, 0.01},
       {0.0049, 0.0015},
       {0.002, 0.0002},
       {0.01, 0.01},
       {0.0114, 0.0015},
       {0.0318, 0.0017}},
      {{0.01, 0.01},
       {0.0064, 0.004},
       {0.01, 0.01},
       {0.0053, 0.0014},
       {0.001, 0.0002},
       {0.01, 0.01},
       {0.01, 0.0029},
       {0.0127, 0.0015}}};
  for (size_t c = 0; c < kSolverNumberClasses; ++c)
    for (size_t m = 0; m < kSolverMarks; ++m)
      for (size_t side = 0; side < 2; ++side)
        Expect(
            model.presence.rate_init[c][m][side] == rates[c][m][side],
            std::string("The rate of class ") + SolverNumberClassNames()[c] + ", mark " + marks[m] +
                (side ? ", off the ice" : ", on the ice"));

  // Decoder L's four age tables.
  Expect(
      Same(
          model.lineup.stop_leave_by_age,
          {{5.0, 0.078},
           {15.0, 0.148},
           {25.0, 0.339},
           {37.5, 0.511},
           {52.5, 0.675},
           {70.0, 0.757},
           {90.0, 0.8},
           {115.0, 0.846},
           {150.0, 0.725}}),
      "Leaving at a stoppage, by time on the ice");
  Expect(
      Same(
          model.lineup.stop_enter_by_rest,
          {{15.0, 0.03},
           {37.5, 0.069},
           {52.5, 0.163},
           {75.0, 0.288},
           {105.0, 0.29},
           {150.0, 0.357},
           {210.0, 0.43},
           {300.0, 0.3},
           {480.0, 0.205}}),
      "Entering at a stoppage, by rest");
  Expect(
      Same(
          model.lineup.fly_leave_by_age,
          {{5.0, 0.00042},
           {15.0, 0.00011},
           {25.0, 0.00025},
           {37.5, 0.00125},
           {52.5, 0.0053},
           {70.0, 0.00852},
           {90.0, 0.01243},
           {115.0, 0.01335},
           {150.0, 0.01002}}),
      "Leaving on the fly, by time on the ice");
  Expect(
      Same(
          model.lineup.fly_enter_by_rest,
          {{15.0, 0.00018},
           {37.5, 0.00017},
           {52.5, 0.00036},
           {75.0, 0.00188},
           {105.0, 0.00288},
           {150.0, 0.00347},
           {210.0, 0.00445},
           {300.0, 0.00401},
           {480.0, 0.00317}}),
      "Entering on the fly, by rest");

  // The vote's weights.
  const auto& shift = model.vote.confidence_weights;
  Expect(
      shift.bias == -0.6545 && shift.votes_minus_2 == 1.8984 && shift.posterior == 1.8111 &&
          shift.log1p_reads == 0.5218 && shift.weak_number == -0.6273,
      "The weights of a shift's confidence");
  const auto& alone = model.vote.candidate_weights;
  Expect(
      alone.bias == -1.1909 && alone.posterior == 2.7745 && alone.by_presence == -1.5817,
      "The weights of a candidate's confidence");

  // A model the build lacks is refused by its name.
  for (const char* id : {"solver-v2", "", "solver-v1 ", "play-v1", "solver"})
    Expect(
        Refuses(
            LoadSolverModel(id).status(),
            absl::StatusCode::kNotFound,
            std::string("This build holds no solver model ") + id + " (it holds solver-v1)"),
        std::string("No model is called '") + id + "'");
}

void TheReader(const std::string& text) {
  // The file's own text reads as the embedded model does.
  const SolverModel embedded = Take(LoadSolverModel("solver-v1"), "solver-v1 loads");
  const SolverModel read = Take(ParseSolverModel(text), "the model's file reads");
  Expect(
      read.id == embedded.id && read.paths.w2_stock == embedded.paths.w2_stock &&
          read.presence.rate_init == embedded.presence.rate_init &&
          read.lineup.fly_enter_by_rest == embedded.lineup.fly_enter_by_rest &&
          read.vote.candidate_weights.by_presence == embedded.vote.candidate_weights.by_presence,
      "The embedded model is the file");

  const auto refused = [&](const std::string& changed, const std::string& words) {
    Expect(Refuses(ParseSolverModel(changed).status(), absl::StatusCode::kInvalidArgument, words), words);
  };
  // What is no model at all.
  Expect(
      ParseSolverModel("{").status().code() == absl::StatusCode::kInvalidArgument &&
          ParseSolverModel("{").status().message().substr(0, 24) == "solver model: not JSON: " &&
          ParseSolverModel("{").status().message().size() > 24,
      "Text that is no JSON is refused with the parser's own words");
  Expect(ParseSolverModel("").status().code() == absl::StatusCode::kInvalidArgument, "No text is no model");
  refused("[1, 2]", "solver model: not a JSON object");
  refused("17", "solver model: not a JSON object");
  refused("{}", "solver model: id is missing");
  refused(With(text, "\"id\": \"solver-v1\"", "\"id\": 1"), "solver model: id is not text");
  refused(With(text, "\"id\": \"solver-v1\"", "\"id\": [\"solver-v1\"]"), "solver model: id is not text");

  // Decoder T.
  refused(With(text, "\"paths\": {", "\"path\": {"), "solver model: paths is missing");
  refused(With(text, "\"paths\": {", "\"paths\": 3, \"x\": {"), "solver model: paths is not an object");
  refused(With(text, "\"w2_pinned\"", "\"w2_pinne\""), "solver model: paths.w2_pinned is missing");
  refused(With(text, "\"w2_stock\"", "\"w2stock\""), "solver model: paths.w2_stock is missing");
  refused(With(text, "\"w2_agree\"", "\"w2-agree\""), "solver model: paths.w2_agree is missing");
  refused(
      With(text, "\"w2_pinned\": [1.4, 2.8]", "\"w2_pinned\": [1.4]"),
      "solver model: paths.w2_pinned is not a list of two numbers");
  refused(
      With(text, "\"w2_pinned\": [1.4, 2.8]", "\"w2_pinned\": [1.4, 2.8, 3.0]"),
      "solver model: paths.w2_pinned is not a list of two numbers");
  refused(
      With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": 3.0"),
      "solver model: paths.w2_stock is not a list of two numbers");
  refused(
      With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": [\"3.0\", 4.0]"),
      "solver model: paths.w2_stock[0] is not a number");
  refused(
      With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": [3.0, null]"),
      "solver model: paths.w2_stock[1] is not a number");
  refused(With(text, "\"w2_agree\": 0.5", "\"w2_agree\": \"0.5\""), "solver model: paths.w2_agree is not a number");
  refused(With(text, "\"w2_agree\": 0.5", "\"w2_agree\": [0.5]"), "solver model: paths.w2_agree is not a number");
  refused(With(text, "\"w2_agree\": 0.5", "\"w2_agree\": true"), "solver model: paths.w2_agree is not a number");
  // A whole number is a number.
  const SolverModel whole =
      Take(ParseSolverModel(With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": [3, 5]")), "whole numbers");
  Expect(whole.paths.w2_stock == (std::array<double, 2>{3.0, 5.0}), "A whole number is read as a number");
  // No weight of a read is below 0, and each may be 0.
  refused(
      With(text, "\"w2_pinned\": [1.4, 2.8]", "\"w2_pinned\": [-0.001, 2.8]"),
      "solver model: paths.w2_pinned[0] is a weight below 0");
  refused(
      With(text, "\"w2_pinned\": [1.4, 2.8]", "\"w2_pinned\": [1.4, -2.8]"),
      "solver model: paths.w2_pinned[1] is a weight below 0");
  refused(
      With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": [-3.0, 4.0]"),
      "solver model: paths.w2_stock[0] is a weight below 0");
  refused(
      With(text, "\"w2_stock\": [3.0, 4.0]", "\"w2_stock\": [3.0, -1e-9]"),
      "solver model: paths.w2_stock[1] is a weight below 0");
  refused(With(text, "\"w2_agree\": 0.5", "\"w2_agree\": -0.5"), "solver model: paths.w2_agree is a weight below 0");
  const SolverModel weightless = Take(
      ParseSolverModel(With(
          With(
              With(text, "\"w2_pinned\": [1.4, 2.8]", "\"w2_pinned\": [0, 0.0]"),
              "\"w2_stock\": [3.0, 4.0]",
              "\"w2_stock\": [0.0, 0]"),
          "\"w2_agree\": 0.5",
          "\"w2_agree\": 0")),
      "weights of 0");
  Expect(
      weightless.paths.w2_pinned == (std::array<double, 2>{0.0, 0.0}) &&
          weightless.paths.w2_stock == (std::array<double, 2>{0.0, 0.0}) && weightless.paths.w2_agree == 0.0,
      "A weight may be 0");

  // Decoder P.
  refused(With(text, "\"presence\": {", "\"presenc\": {"), "solver model: presence is missing");
  refused(With(text, "\"presence\": {", "\"presence\": [], \"x\": {"), "solver model: presence is not an object");
  refused(With(text, "\"rate_init\": {", "\"rate\": {"), "solver model: presence.rate_init is missing");
  refused(
      With(text, "\"rate_init\": {", "\"rate_init\": 1, \"x\": {"),
      "solver model: presence.rate_init is not an object");
  refused(With(text, "\"two\": {", "\"twos\": {"), "solver model: presence.rate_init.two is missing");
  refused(With(text, "\"ten\": {", "\"tens\": {"), "solver model: presence.rate_init.ten is missing");
  refused(With(text, "\"one\": {", "\"ones\": {"), "solver model: presence.rate_init.one is missing");
  refused(With(text, "\"ten\": {", "\"ten\": 10, \"x\": {"), "solver model: presence.rate_init.ten is not an object");
  refused(
      With(text, "\"1,0\": [0.0127, 0.0032]", "\"1.0\": [0.0127, 0.0032]"),
      "solver model: presence.rate_init.two.1,0 is missing");
  refused(
      With(text, "\"3,2\": [0.0127, 0.0015]", "\"3,3\": [0.0127, 0.0015]"),
      "solver model: presence.rate_init.one.3,2 is missing");
  refused(
      With(text, "\"2,2\": [0.002, 0.0002]", "\"2,2\": [0.002]"),
      "solver model: presence.rate_init.ten.2,2 is not a list of two numbers");
  refused(
      With(text, "\"2,2\": [0.002, 0.0002]", "\"2,2\": [0.002, \"x\"]"),
      "solver model: presence.rate_init.ten.2,2[1] is not a number");
  refused(
      With(text, "\"2,1\": [0.0051, 9e-05]", "\"2,1\": [0.0051, 0]"),
      "solver model: presence.rate_init.two.2,1 holds a rate that is not above 0");
  refused(
      With(text, "\"2,1\": [0.0051, 9e-05]", "\"2,1\": [0.0, 9e-05]"),
      "solver model: presence.rate_init.two.2,1 holds a rate that is not above 0");
  refused(
      With(text, "\"3,1\": [0.01, 0.0029]", "\"3,1\": [0.01, -0.0029]"),
      "solver model: presence.rate_init.one.3,1 holds a rate that is not above 0");
  refused(
      With(text, "\"3,1\": [0.01, 0.0029]", "\"3,1\": [-0.01, 0.0029]"),
      "solver model: presence.rate_init.one.3,1 holds a rate that is not above 0");

  // Decoder L.
  refused(With(text, "\"lineup\": {", "\"line-up\": {"), "solver model: lineup is missing");
  refused(With(text, "\"lineup\": {", "\"lineup\": \"\", \"x\": {"), "solver model: lineup is not an object");
  for (const char* table : {"stop_leave_by_age", "stop_enter_by_rest", "fly_leave_by_age", "fly_enter_by_rest"}) {
    const std::string name = std::string("\"") + table + "\"";
    refused(With(text, name, "\"other\""), std::string("solver model: lineup.") + table + " is missing");
    refused(
        With(text, name + ": [", name + ": 5, \"x\": ["),
        std::string("solver model: lineup.") + table + " is not a list of knots");
    refused(
        With(text, name + ": [", name + ": [], \"x\": ["),
        std::string("solver model: lineup.") + table + " is not a list of knots");
  }
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], 15.0"),
      "solver model: lineup.stop_leave_by_age[1] is not a list of two numbers");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [15.0, 0.148, 1.0]"),
      "solver model: lineup.stop_leave_by_age[1] is not a list of two numbers");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [\"15.0\", 0.148]"),
      "solver model: lineup.stop_leave_by_age[1][0] is not a number");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [15.0, {}]"),
      "solver model: lineup.stop_leave_by_age[1][1] is not a number");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [5.0, 0.148]"),
      "solver model: lineup.stop_leave_by_age[1] does not lie after the knot before it");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [4.0, 0.148]"),
      "solver model: lineup.stop_leave_by_age[1] does not lie after the knot before it");
  refused(
      With(text, "[300.0, 0.3], [480.0, 0.205]", "[300.0, 0.3], [299.0, 0.205]"),
      "solver model: lineup.stop_enter_by_rest[8] does not lie after the knot before it");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.0], [15.0, 0.148]"),
      "solver model: lineup.stop_leave_by_age[0] holds no probability between 0 and 1");
  refused(
      With(text, "[5.0, 0.078], [15.0, 0.148]", "[5.0, 0.078], [15.0, 1.0]"),
      "solver model: lineup.stop_leave_by_age[1] holds no probability between 0 and 1");
  refused(
      With(text, "[5.0, 0.00042]", "[5.0, -0.00042]"),
      "solver model: lineup.fly_leave_by_age[0] holds no probability between 0 and 1");
  refused(
      With(text, "[480.0, 0.00317]", "[480.0, 1.5]"),
      "solver model: lineup.fly_enter_by_rest[8] holds no probability between 0 and 1");
  // A table of one knot is a table, and the first knot may lie anywhere.
  const SolverModel flat = Take(
      ParseSolverModel(With(text, "\"fly_enter_by_rest\": [", "\"fly_enter_by_rest\": [[-3.0, 0.5]], \"was\": [")),
      "a table of one knot");
  Expect(Same(flat.lineup.fly_enter_by_rest, {{-3.0, 0.5}}), "One knot is a flat table");

  // The vote.
  refused(With(text, "\"vote\": {", "\"votes\": {"), "solver model: vote is missing");
  refused(With(text, "\"vote\": {", "\"vote\": 2, \"x\": {"), "solver model: vote is not an object");
  refused(With(text, "\"confidence_weights\"", "\"confidence\""), "solver model: vote.confidence_weights is missing");
  refused(
      With(text, "\"confidence_weights\": {", "\"confidence_weights\": [], \"x\": {"),
      "solver model: vote.confidence_weights is not an object");
  refused(With(text, "\"candidate_weights\"", "\"candidate\""), "solver model: vote.candidate_weights is missing");
  refused(
      With(text, "\"candidate_weights\": {", "\"candidate_weights\": 0, \"x\": {"),
      "solver model: vote.candidate_weights is not an object");
  for (const char* weight : {"bias", "votes_minus_2", "posterior", "log1p_reads", "weak_number"})
    refused(
        With(text, std::string("\"") + weight + "\"", "\"x\""),
        std::string("solver model: vote.confidence_weights.") + weight + " is missing");
  refused(
      With(text, "\"votes_minus_2\": 1.8984", "\"votes_minus_2\": \"1.8984\""),
      "solver model: vote.confidence_weights.votes_minus_2 is not a number");
  refused(
      With(text, "\"weak_number\": -0.6273", "\"weak_number\": null"),
      "solver model: vote.confidence_weights.weak_number is not a number");
  // The candidate's weights stand after the shift's: the names both have are changed in the second place.
  const size_t second = text.find("\"candidate_weights\"");
  if (second == std::string::npos) {
    std::cerr << "FAILED: the model's text holds no candidate weights\n";
    std::exit(1);
  }
  for (const char* weight : {"bias", "posterior", "by_presence"})
    refused(
        text.substr(0, second) + With(text.substr(second), std::string("\"") + weight + "\"", "\"x\""),
        std::string("solver model: vote.candidate_weights.") + weight + " is missing");
  refused(
      With(text, "\"by_presence\": -1.5817", "\"by_presence\": []"),
      "solver model: vote.candidate_weights.by_presence is not a number");
  // What a model holds besides is not read.
  Expect(
      ParseSolverModel(With(text, "\"vote\": {", "\"more\": {\"x\": [1, 2]}, \"vote\": {")).ok(),
      "A member the reader does not know is passed over");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_model_test MODEL.json\n";
    return 2;
  }
  std::ifstream file(argv[1]);
  std::stringstream text;
  text << file.rdbuf();
  if (!file || text.str().empty()) {
    std::cerr << "FAILED: cannot read " << argv[1] << '\n';
    return 1;
  }
  TheNumbers();
  TheReader(text.str());
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_model_test: all expectations hold\n";
  return 0;
}
