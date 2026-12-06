#include "AmdProgressScreen.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace hm::program {
namespace {
std::string Clock(uint64_t ns) {
  uint64_t seconds = ns / 1'000'000'000;
  std::ostringstream text;
  text << std::setfill('0') << std::setw(2) << seconds / 3600 << ":" << std::setw(2) << seconds % 3600 / 60 << ":"
       << std::setw(2) << seconds % 60;
  return text.str();
}
std::string Fixed(double value) {
  if (!std::isfinite(value))
    return "--";
  std::ostringstream text;
  text << std::fixed << std::setprecision(2) << value;
  return text.str();
}
} // namespace

TerminalProgressSnapshot StartingProgressSnapshot(const ProgressScreenRun& run) {
  TerminalProgressSnapshot snapshot;
  snapshot.title = run.game;
  snapshot.stats.push_back({"Status", "starting"});
  snapshot.stats.push_back({"Stage", "configuration"});
  snapshot.completed_text = Clock(0);
  snapshot.total_text = "--:--:--";
  return snapshot;
}

TerminalProgressSnapshot ProgressSnapshot(const ProgressScreenRun& run, const ProgressScreenState& state) {
  TerminalProgressSnapshot snapshot;
  snapshot.title = run.game;
  const uint64_t remaining = state.horizon_ns > state.position_ns ? state.horizon_ns - state.position_ns : 0;
  snapshot.stats.push_back({"Output FPS", Fixed(state.fps) + " (" + Fixed(state.average_fps) + ")"});
  snapshot.stats.push_back({"Dataset length", Clock(state.horizon_ns)});
  snapshot.stats.push_back({"Processed", Clock(state.position_ns)});
  snapshot.stats.push_back({"Remaining", Clock(remaining)});
  snapshot.stats.push_back({"ETA", state.eta_ns ? Clock(*state.eta_ns) : std::string("--:--:--")});
  snapshot.stats.push_back({"Speed", state.speed > 0 ? Fixed(state.speed) + "x" : std::string("warming up")});
  snapshot.stats.push_back({"Stage", "0"});
  // A Program run reads the two cameras and stitches them.
  snapshot.stats.push_back({"Sources", "2"});
  snapshot.stats.push_back({"Sinks", std::to_string(run.sinks)});
  snapshot.stats.push_back({"Stitching", "ENABLED"});
  if (run.audio)
    snapshot.stats.push_back({"Audio", "1 bin"});
  snapshot.completed_text = Clock(state.position_ns);
  snapshot.total_text = Clock(state.horizon_ns);
  snapshot.completed = state.position_ns / 1'000'000'000;
  snapshot.total = std::max<uint64_t>(1, state.horizon_ns / 1'000'000'000);
  snapshot.complete = state.position_ns >= state.horizon_ns;
  return snapshot;
}

TerminalProgressGraphSnapshot ProgressGraphSnapshot(const pipeline::GstPipelineGraphInfo& graph) {
  // The pipeline is the element without a parent. Every other element stands
  // as the one directly in the pipeline that holds it.
  std::string top;
  for (const auto& element : graph.elements)
    if (element.parent_path.empty())
      top = element.path;
  std::map<std::string, std::string> parent, name;
  for (const auto& element : graph.elements) {
    parent[element.path] = element.parent_path;
    name[element.path] = element.name;
  }
  const auto node_of = [&](std::string path) {
    while (!path.empty() && parent[path] != top)
      path = parent[path];
    return path.empty() ? std::string() : name[path];
  };
  std::set<std::string> nodes;
  for (const auto& element : graph.elements)
    if (element.parent_path == top && !element.path.empty() && element.path != top)
      nodes.insert(element.name);
  std::set<std::pair<std::string, std::string>> edges;
  for (const auto& link : graph.connections) {
    const auto from = node_of(link.source_path), to = node_of(link.sink_path);
    if (!from.empty() && !to.empty() && from != to)
      edges.emplace(from, to);
  }
  // The longest path that ends at each node. A graph of elements has no
  // cycle; the count of rounds keeps this finite if a snapshot ever had one.
  std::map<std::string, int> degree;
  for (const auto& node : nodes)
    degree[node] = 0;
  for (size_t round = 0; round < nodes.size(); ++round) {
    bool changed = false;
    for (const auto& [from, to] : edges)
      if (degree[to] < degree[from] + 1) {
        degree[to] = degree[from] + 1;
        changed = true;
      }
    if (!changed)
      break;
  }
  TerminalProgressGraphSnapshot snapshot;
  std::vector<std::pair<int, std::string>> ordered;
  for (const auto& node : nodes)
    ordered.emplace_back(degree[node], node);
  std::sort(ordered.begin(), ordered.end());
  for (const auto& [depth, node] : ordered) {
    snapshot.nodes.push_back({node, depth, true, std::nullopt});
    snapshot.order.push_back(node);
    snapshot.max_degree = std::max(snapshot.max_degree, depth);
  }
  for (const auto& [from, to] : edges)
    snapshot.edges.push_back({from, to});
  return snapshot;
}
} // namespace hm::program
