// What the terminal progress screen shows of an AMD Program run.
#include <gst/gst.h>

#include <iostream>
#include <stdexcept>

#include "AmdProgressScreen.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
std::string Rows(const hm::TerminalProgressSnapshot& snapshot) {
  std::string rows;
  for (const auto& stat : snapshot.stats)
    rows += stat.label + "=" + stat.value + ";";
  return rows;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    using hm::program::ProgressGraphSnapshot;
    using hm::program::ProgressSnapshot;
    using hm::program::StartingProgressSnapshot;
    const hm::program::ProgressScreenRun run{"a-game", 2, true};

    // Before the first pair.
    auto snapshot = StartingProgressSnapshot(run);
    Check(
        snapshot.title == "a-game" && Rows(snapshot) == "Status=starting;Stage=configuration;" &&
            snapshot.completed_text == "00:00:00" && snapshot.total_text == "--:--:--" && !snapshot.total &&
            !snapshot.complete,
        "the starting screen: " + Rows(snapshot));

    // One playback record: 61.5 s of an hour and a second, at 2.5 times the source's speed.
    hm::program::ProgressScreenState state;
    state.position_ns = 61'500'000'000;
    state.horizon_ns = 3'601'000'000'000;
    state.eta_ns = 1'415'800'000'000;
    state.speed = 2.5;
    state.fps = 149.85;
    state.average_fps = 148.126;
    snapshot = ProgressSnapshot(run, state);
    Check(
        Rows(snapshot) ==
            "Output FPS=149.85 (148.13);Dataset length=01:00:01;Processed=00:01:01;Remaining=00:58:59;ETA=00:23:35;"
            "Speed=2.50x;Stage=0;Sources=2;Sinks=2;Stitching=ENABLED;Audio=1 bin;",
        "the screen's rows: " + Rows(snapshot));
    Check(
        snapshot.title == "a-game" && snapshot.completed == 61 && snapshot.total == 3601 &&
            snapshot.completed_text == "00:01:01" && snapshot.total_text == "01:00:01" && !snapshot.complete,
        "the screen's bar");
    // Before a speed is known there is no time left to give, and a run without audio has no audio row.
    state.eta_ns.reset();
    state.speed = 0;
    snapshot = ProgressSnapshot({"a-game", 1, false}, state);
    Check(
        Rows(snapshot).find("ETA=--:--:--;Speed=warming up;") != std::string::npos &&
            Rows(snapshot).find("Sinks=1;") != std::string::npos && Rows(snapshot).find("Audio") == std::string::npos,
        "the rows without a speed or audio: " + Rows(snapshot));
    // At the end the bar is complete, and a run of less than a second still has a bar of one.
    state.position_ns = state.horizon_ns = 250'000'000;
    snapshot = ProgressSnapshot(run, state);
    Check(snapshot.complete && snapshot.completed == 0 && snapshot.total == 1, "the bar at the end of a short run");
    // The screen draws these rows.
    const auto drawn =
        hm::TerminalProgressUi::renderForTest({}, ProgressSnapshot(run, state), std::nullopt, {}, 100, 30);
    for (const char* shown : {"a-game", "Output FPS", "Dataset length", "Processed", "Stitching"})
      Check(drawn.find(shown) != std::string::npos, std::string("the screen does not draw ") + shown);

    // The graph panel. A bin stands for what it holds, so a link into it is a link to it, and a link
    // between two of its own elements is none.
    hm::pipeline::GstPipelineGraphInfo graph;
    const auto element = [&](const char* path, const char* parent, const char* name) {
      hm::pipeline::GstElementInfo info;
      info.path = path;
      info.parent_path = parent;
      info.name = name;
      graph.elements.push_back(info);
    };
    element("p", "", "pipeline");
    element("p/a", "p", "a");
    element("p/b", "p", "b");
    element("p/c", "p", "c");
    element("p/c/x", "p/c", "x");
    element("p/c/y", "p/c", "y");
    element("p/d", "p", "d");
    graph.connections = {
        {"p/a", "src", "p/b", "sink"},
        {"p/b", "src", "p/c/x", "sink"},
        {"p/c/x", "src", "p/c/y", "sink"},
        {"p/c/y", "src", "p/d", "sink"},
        {"p/a", "src_1", "p/d", "sink_1"}};
    auto panel = ProgressGraphSnapshot(graph);
    std::string nodes, edges;
    for (const auto& node : panel.nodes)
      nodes += node.name + ":" + std::to_string(node.degree) + (node.active ? "" : "!") + ";";
    for (const auto& edge : panel.edges)
      edges += edge.from + ">" + edge.to + ";";
    Check(nodes == "a:0;b:1;c:2;d:3;" && panel.max_degree == 3, "the panel's nodes: " + nodes);
    Check(edges == "a>b;a>d;b>c;c>d;", "the panel's edges: " + edges);
    Check(panel.order == std::vector<std::string>({"a", "b", "c", "d"}), "the panel's order");
    Check(ProgressGraphSnapshot({}).nodes.empty(), "an empty graph has nodes");

    // A graph as the property service reads it from a pipeline.
    GError* error = nullptr;
    GstElement* pipeline =
        gst_parse_launch("videotestsrc name=first ! queue name=second ! fakesink name=third", &error);
    Check(pipeline && !error, "the test's pipeline");
    panel = ProgressGraphSnapshot(hm::pipeline::inspectPipelineGraph(pipeline));
    nodes.clear();
    edges.clear();
    for (const auto& node : panel.nodes)
      nodes += node.name + ":" + std::to_string(node.degree) + ";";
    for (const auto& edge : panel.edges)
      edges += edge.from + ">" + edge.to + ";";
    Check(
        nodes == "first:0;second:1;third:2;" && edges == "first>second;second>third;",
        "a read graph: " + nodes + edges);
    gst_object_unref(pipeline);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
