#include "hstream/src/libs/shifts/SolverModel.h"

#include <json-glib/json-glib.h>

#include <algorithm>
#include <memory>
#include <utility>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "src/libs/shifts/SolverModelV1.h"

namespace hm::shifts {
namespace {

// The models this build holds: an id and the text of its file.
struct EmbeddedModel {
  const char* id;
  const char* text;
};
constexpr EmbeddedModel kModels[] = {{"solver-v1", kSolverModelV1}};

constexpr std::array<const char*, kSolverNumberClasses> kClassNames = {"two", "ten", "one"};
constexpr std::array<const char*, kSolverMarks> kMarkNames = {"1,0", "1,1", "2,0", "2,1", "2,2", "3,0", "3,1", "3,2"};

absl::Status Refused(const std::string& member, const char* why) {
  return absl::InvalidArgumentError(absl::StrCat("solver model: ", member, " ", why));
}
absl::Status Member(JsonObject* object, const std::string& path, const char* name, JsonNode** node) {
  *node = json_object_get_member(object, name);
  return *node ? absl::OkStatus() : Refused(path + name, "is missing");
}
absl::Status Object(JsonObject* parent, const std::string& path, const char* name, JsonObject** object) {
  JsonNode* node = nullptr;
  if (const auto status = Member(parent, path, name, &node); !status.ok())
    return status;
  if (!JSON_NODE_HOLDS_OBJECT(node))
    return Refused(path + name, "is not an object");
  *object = json_node_get_object(node);
  return absl::OkStatus();
}
absl::Status NumberOf(JsonNode* node, const std::string& where, double* value) {
  // A node that holds an object, a list or null has a type of its own, which is no number's.
  if (json_node_get_value_type(node) != G_TYPE_DOUBLE && json_node_get_value_type(node) != G_TYPE_INT64)
    return Refused(where, "is not a number");
  *value = json_node_get_double(node);
  return absl::OkStatus();
}
absl::Status Number(JsonObject* object, const std::string& path, const char* name, double* value) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  return NumberOf(node, path + name, value);
}
// A list of exactly two numbers.
absl::Status PairOf(JsonNode* node, const std::string& where, std::array<double, 2>* values) {
  if (!JSON_NODE_HOLDS_ARRAY(node) || json_array_get_length(json_node_get_array(node)) != 2)
    return Refused(where, "is not a list of two numbers");
  for (guint i = 0; i < 2; ++i)
    if (const auto status = NumberOf(
            json_array_get_element(json_node_get_array(node), i), absl::StrCat(where, "[", i, "]"), &(*values)[i]);
        !status.ok())
      return status;
  return absl::OkStatus();
}
absl::Status Pair(JsonObject* object, const std::string& path, const char* name, std::array<double, 2>* values) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  return PairOf(node, path + name, values);
}
// A table by age. Each value is a probability that is neither 0 nor 1: the decoder takes the logarithm of
// it and of what is left of 1.
absl::Status AgeTable(JsonObject* object, const std::string& path, const char* name, SolverAgeTable* table) {
  JsonNode* node = nullptr;
  if (const auto status = Member(object, path, name, &node); !status.ok())
    return status;
  const std::string where = path + name;
  if (!JSON_NODE_HOLDS_ARRAY(node) || json_array_get_length(json_node_get_array(node)) == 0)
    return Refused(where, "is not a list of knots");
  JsonArray* knots = json_node_get_array(node);
  for (guint i = 0; i < json_array_get_length(knots); ++i) {
    const std::string knot = absl::StrCat(where, "[", i, "]");
    std::array<double, 2> values{};
    if (const auto status = PairOf(json_array_get_element(knots, i), knot, &values); !status.ok())
      return status;
    if (i > 0 && !(values[0] > table->back()[0]))
      return Refused(knot, "does not lie after the knot before it");
    if (!(values[1] > 0 && values[1] < 1))
      return Refused(knot, "holds no probability between 0 and 1");
    table->push_back(values);
  }
  return absl::OkStatus();
}

} // namespace

const std::array<const char*, kSolverNumberClasses>& SolverNumberClassNames() {
  return kClassNames;
}

const std::array<const char*, kSolverMarks>& SolverMarkNames() {
  return kMarkNames;
}

std::vector<std::string> SolverModelIds() {
  std::vector<std::string> ids;
  for (const auto& model : kModels)
    ids.emplace_back(model.id);
  return ids;
}

absl::StatusOr<SolverModel> LoadSolverModel(std::string_view id) {
  for (const auto& model : kModels)
    if (id == model.id)
      return ParseSolverModel(model.text);
  return absl::NotFoundError(
      absl::StrCat("This build holds no solver model ", id, " (it holds ", absl::StrJoin(SolverModelIds(), ", "), ")"));
}

absl::StatusOr<SolverModel> ParseSolverModel(std::string_view json) {
  const std::unique_ptr<JsonParser, void (*)(JsonParser*)> parser(
      json_parser_new(), [](JsonParser* p) { g_object_unref(p); });
  GError* error = nullptr;
  if (!json_parser_load_from_data(parser.get(), json.data(), static_cast<gssize>(json.size()), &error)) {
    const absl::Status status = absl::InvalidArgumentError(absl::StrCat("solver model: not JSON: ", error->message));
    g_clear_error(&error);
    return status;
  }
  JsonNode* root = json_parser_get_root(parser.get());
  if (!root || !JSON_NODE_HOLDS_OBJECT(root))
    return absl::InvalidArgumentError("solver model: not a JSON object");
  JsonObject* top = json_node_get_object(root);

  SolverModel model;
  JsonNode* node = nullptr;
  if (const auto status = Member(top, "", "id", &node); !status.ok())
    return status;
  if (json_node_get_value_type(node) != G_TYPE_STRING)
    return Refused("id", "is not text");
  model.id = json_node_get_string(node);

  JsonObject* paths = nullptr;
  if (const auto status = Object(top, "", "paths", &paths); !status.ok())
    return status;
  for (const auto& [name, weights] :
       {std::pair{"w2_pinned", &model.paths.w2_pinned}, std::pair{"w2_stock", &model.paths.w2_stock}}) {
    if (const auto status = Pair(paths, "paths.", name, weights); !status.ok())
      return status;
    const auto below = std::find_if(weights->begin(), weights->end(), [](double weight) { return weight < 0; });
    if (below != weights->end())
      return Refused(absl::StrCat("paths.", name, "[", below - weights->begin(), "]"), "is a weight below 0");
  }
  if (const auto status = Number(paths, "paths.", "w2_agree", &model.paths.w2_agree); !status.ok())
    return status;
  if (model.paths.w2_agree < 0)
    return Refused("paths.w2_agree", "is a weight below 0");

  JsonObject* presence = nullptr;
  if (const auto status = Object(top, "", "presence", &presence); !status.ok())
    return status;
  JsonObject* rates = nullptr;
  if (const auto status = Object(presence, "presence.", "rate_init", &rates); !status.ok())
    return status;
  for (size_t c = 0; c < kSolverNumberClasses; ++c) {
    JsonObject* marks = nullptr;
    if (const auto status = Object(rates, "presence.rate_init.", kClassNames[c], &marks); !status.ok())
      return status;
    const std::string path = absl::StrCat("presence.rate_init.", kClassNames[c], ".");
    for (size_t m = 0; m < kSolverMarks; ++m) {
      auto& rate = model.presence.rate_init[c][m];
      if (const auto status = Pair(marks, path, kMarkNames[m], &rate); !status.ok())
        return status;
      // The decoder divides the rate on the ice by the rate off it and takes the logarithm.
      if (!(rate[0] > 0 && rate[1] > 0))
        return Refused(path + kMarkNames[m], "holds a rate that is not above 0");
    }
  }

  JsonObject* lineup = nullptr;
  if (const auto status = Object(top, "", "lineup", &lineup); !status.ok())
    return status;
  for (const auto& [name, table] :
       {std::pair{"stop_leave_by_age", &model.lineup.stop_leave_by_age},
        std::pair{"stop_enter_by_rest", &model.lineup.stop_enter_by_rest},
        std::pair{"fly_leave_by_age", &model.lineup.fly_leave_by_age},
        std::pair{"fly_enter_by_rest", &model.lineup.fly_enter_by_rest}})
    if (const auto status = AgeTable(lineup, "lineup.", name, table); !status.ok())
      return status;

  JsonObject* vote = nullptr;
  if (const auto status = Object(top, "", "vote", &vote); !status.ok())
    return status;
  JsonObject* confidence = nullptr;
  if (const auto status = Object(vote, "vote.", "confidence_weights", &confidence); !status.ok())
    return status;
  auto& shift = model.vote.confidence_weights;
  for (const auto& [name, value] :
       {std::pair{"bias", &shift.bias},
        std::pair{"votes_minus_2", &shift.votes_minus_2},
        std::pair{"posterior", &shift.posterior},
        std::pair{"log1p_reads", &shift.log1p_reads},
        std::pair{"weak_number", &shift.weak_number}})
    if (const auto status = Number(confidence, "vote.confidence_weights.", name, value); !status.ok())
      return status;
  JsonObject* candidate = nullptr;
  if (const auto status = Object(vote, "vote.", "candidate_weights", &candidate); !status.ok())
    return status;
  auto& alone = model.vote.candidate_weights;
  for (const auto& [name, value] :
       {std::pair{"bias", &alone.bias},
        std::pair{"posterior", &alone.posterior},
        std::pair{"by_presence", &alone.by_presence}})
    if (const auto status = Number(candidate, "vote.candidate_weights.", name, value); !status.ok())
      return status;
  return model;
}

} // namespace hm::shifts
