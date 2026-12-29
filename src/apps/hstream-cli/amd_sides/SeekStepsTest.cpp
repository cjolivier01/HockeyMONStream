// The replacement of the sources at a seek, for AMD (SeekSteps.h): the nine steps, asked over stand-ins.
//
// The sources are bins the test builds by hand out of GStreamer's own elements, as NVIDIA's steps are
// tested over (apps-common/SeekStepsTest.cpp): a bin with something inside that makes pictures and the one
// pad that carries them, and pads of no element that stand for what the sources feed and keep every event
// they are sent, with its number. The sources' side is three functions that write down what they are
// asked, and the run's outputs are stand-in parties of a RunSeek of the test's own. One list holds what
// the outputs, the pads fed and the sources' side were told, in the order they were told it. The mux that
// is given a launch's settings is the one both backends build. Nothing is decoded and nothing is started
// past READY: no device.
// docs/gpu-backend-one-application-plan.md, unit 29.
#include <gst/gst.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/SeekSteps.h"

namespace {
using hm::application::amd::RunSeek;
using hm::application::amd::SeekOwner;
using hm::application::amd::SeekSteps;
using hm::sources::SeekRecord;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// What the steps say on the standard error, through GLib.
std::string complained;
void Complain(const gchar* text) {
  complained += text;
}

// The warnings and criticals GLib's log is given: a step that hands GStreamer what it refuses is told so
// there and goes on. A case that asks for no refusal expects none.
int logged = 0;
GLogWriterOutput CountLogged(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) {
    // A step that is told off without end has to end the test, not fill a log until a time limit.
    if (++logged > 200) {
      std::cerr << "FAILED: GStreamer told a step off more than 200 times\n";
      std::_Exit(1);
    }
  }
  return g_log_writer_default(level, fields, count, nullptr);
}

// What was told, in order: to the outputs, to the pads the sources feed, and to the sources' side.
using Log = std::vector<std::string>;

std::string Told(const Log& log) {
  std::string told;
  for (const std::string& entry : log)
    told += (told.empty() ? "" : ", ") + entry;
  return told.empty() ? "nothing" : told;
}

void ExpectTold(Log& log, const Log& expected, const std::string& what) {
  Expect(log == expected, what + ": told " + Told(log) + ", expected " + Told(expected));
  log.clear();
}

std::string Under(guint32 sequence) {
  return " under " + std::to_string(sequence);
}

int References(gpointer object) {
  return GST_OBJECT_REFCOUNT_VALUE(object);
}

GstElement* Make(const char* factory, const char* name = nullptr) {
  GstElement* element = gst_element_factory_make(factory, name);
  if (!element) {
    std::cerr << "FAILED: cannot make a " << factory << '\n';
    std::exit(1);
  }
  return element;
}

GstState StateOf(GstElement* element) {
  GstState state = GST_STATE_VOID_PENDING;
  gst_element_get_state(element, &state, nullptr, GST_SECOND);
  return state;
}

// What the sources feed: a sink pad of no element. It writes down each event of a flush with the number it
// carries, and can turn the end of a flush down.
struct Peer {
  std::string name;
  GstPad* pad = nullptr;
  Log* log = nullptr;
  bool refuses_flush_stop = false;
};

gboolean PeerEvent(GstPad* pad, GstObject*, GstEvent* event) {
  auto* peer = static_cast<Peer*>(g_object_get_data(G_OBJECT(pad), "peer"));
  gboolean taken = TRUE;
  const std::string under = Under(gst_event_get_seqnum(event));
  switch (GST_EVENT_TYPE(event)) {
    case GST_EVENT_FLUSH_START:
      peer->log->push_back(peer->name + " flush-start" + under);
      break;
    case GST_EVENT_FLUSH_STOP: {
      gboolean reset = FALSE;
      gst_event_parse_flush_stop(event, &reset);
      gboolean preserve = FALSE;
      const GstStructure* fields = gst_event_get_structure(event);
      const bool named = fields && gst_structure_get_boolean(fields, "hstream-preserve-playtracker", &preserve);
      peer->log->push_back(
          peer->name + " flush-stop" + (reset ? " reset" : "") + (named && preserve ? " preserve" : "") +
          (gst_pad_is_linked(pad) ? " linked" : " unlinked") + under);
      taken = !peer->refuses_flush_stop;
      break;
    }
    default:
      peer->log->push_back(peer->name + " " + GST_EVENT_TYPE_NAME(event));
  }
  gst_event_unref(event);
  return taken;
}

std::unique_ptr<Peer> MakePeer(const char* name, Log* log) {
  auto peer = std::make_unique<Peer>();
  peer->name = name;
  peer->log = log;
  peer->pad = GST_PAD(gst_object_ref_sink(gst_pad_new(name, GST_PAD_SINK)));
  g_object_set_data(G_OBJECT(peer->pad), "peer", peer.get());
  gst_pad_set_event_function(peer->pad, PeerEvent);
  gst_pad_set_active(peer->pad, TRUE);
  return peer;
}

void Drop(std::unique_ptr<Peer>& peer) {
  gst_pad_set_active(peer->pad, FALSE);
  gst_object_unref(peer->pad);
  peer.reset();
}

// An element that will not go to NULL while told so.
bool refuses_null = false;
struct KeepsRunning {
  GstElement parent;
};
struct KeepsRunningClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(KeepsRunning, keeps_running, GST_TYPE_ELEMENT)
GstStateChangeReturn keeps_running_change_state(GstElement* element, GstStateChange transition) {
  if (refuses_null && GST_STATE_TRANSITION_NEXT(transition) == GST_STATE_NULL)
    return GST_STATE_CHANGE_FAILURE;
  return GST_ELEMENT_CLASS(keeps_running_parent_class)->change_state(element, transition);
}
void keeps_running_class_init(KeepsRunningClass* type) {
  GST_ELEMENT_CLASS(type)->change_state = keeps_running_change_state;
}
void keeps_running_init(KeepsRunning*) {}

// The application's bin for its sources, all zeros until something fills it.
struct Sources {
  std::unique_ptr<NvDsSrcParentBin> record = std::make_unique<NvDsSrcParentBin>();
  NvDsSrcParentBin* operator->() {
    return record.get();
  }
  NvDsSrcParentBin* get() {
    return record.get();
  }
};

// A stand-in for the element an AMD stage's sources are: a bin under the element's name, something inside
// that makes pictures, and the pad that carries them. Floating, as a new element is.
GstElement* PicturesElement() {
  GstElement* bin = gst_bin_new("multi_src_bin");
  GstElement* pictures = Make("fakesrc");
  gst_bin_add(GST_BIN(bin), pictures);
  GstPad* inner = gst_element_get_static_pad(pictures, "src");
  gst_element_add_pad(bin, gst_ghost_pad_new("src", inner));
  gst_object_unref(inner);
  return bin;
}

Sources Pictures() {
  Sources sources;
  sources->bin = PicturesElement();
  return sources;
}

// One more pad on the stand-in, which carries the same pictures under another name.
void AddPad(Sources& sources, const char* name) {
  GstElement* more = Make("fakesrc");
  gst_bin_add(GST_BIN(sources->bin), more);
  GstPad* inner = gst_element_get_static_pad(more, "src");
  gst_element_add_pad(sources->bin, gst_ghost_pad_new(name, inner));
  gst_object_unref(inner);
}

bool Feed(Sources& sources, const std::string& pad_name, Peer& peer) {
  GstPad* pad = gst_element_get_static_pad(sources->bin, pad_name.c_str());
  const bool linked = pad && gst_pad_link(pad, peer.pad) == GST_PAD_LINK_OK;
  if (pad)
    gst_object_unref(pad);
  return linked;
}

struct Asked {
  std::vector<std::string> pads;
  std::string skipped;
};

gboolean Skips(GstPad* pad, gpointer data) {
  auto* asked = static_cast<Asked*>(data);
  asked->pads.emplace_back(GST_PAD_NAME(pad));
  return asked->skipped == GST_PAD_NAME(pad);
}

gboolean SkipsNothing(GstPad*, gpointer) {
  return FALSE;
}

std::string Links(const SeekRecord& record) {
  std::string all;
  for (const auto& link : record.links)
    all += (all.empty() ? "" : " ") + link.name + ":" + std::to_string(link.audio_source);
  return all.empty() ? "none" : all;
}

// The sources' side as the steps know it: four functions that write down what they are asked. What it
// makes is the stand-in above, kept by a reference of the side's own as the real side keeps its element.
struct Side {
  Log* log;
  // The element made last, with the side's reference, and whether the next making fails.
  GstElement* made = nullptr;
  bool cannot_make = false;
  // A making that says it made the sources and names none.
  bool names_none = false;
  // What the side answers where it is asked whether a started source is ready: nothing is ready.
  std::string not_ready;
  // A side that gives no such question.
  bool asks_nothing = false;
  // What the last making was asked with.
  guint count = 0;
  NvDsSourceConfig* configs = nullptr;
  GstElement* mux = nullptr;

  SeekOwner Owner() {
    SeekOwner owner;
    owner.make = [this](guint asked_count, NvDsSourceConfig* asked_configs, NvDsSrcParentBin* sources) -> gboolean {
      log->push_back("make");
      count = asked_count;
      configs = asked_configs;
      if (cannot_make)
        return FALSE;
      if (names_none)
        return TRUE;
      made = GST_ELEMENT(gst_object_ref_sink(PicturesElement()));
      sources->bin = made;
      sources->streammux = mux;
      sources->num_bins = 2;
      sources->has_uri_playlist = TRUE;
      return TRUE;
    };
    owner.release = [this](NvDsSrcParentBin* sources) {
      // Whether the pipeline has given the element up by now, and whether the bin still names it.
      log->push_back(
          std::string("release ") + (sources->bin && GST_OBJECT_PARENT(sources->bin) ? "in" : "out of") +
          " its pipeline");
    };
    owner.interrupt = [this](NvDsSrcParentBin* sources) {
      log->push_back(std::string("interrupt") + (sources->bin ? "" : " of no element"));
    };
    if (!asks_nothing) {
      owner.ready = [this](NvDsSrcParentBin* sources) -> absl::Status {
        // The state the element has when the side is asked: it was started before.
        GstState state = GST_STATE_NULL;
        gst_element_get_state(sources->bin, &state, nullptr, 0);
        log->push_back(std::string("ready in ") + gst_element_state_get_name(state));
        return not_ready.empty() ? absl::OkStatus() : absl::DeadlineExceededError(not_ready);
      };
    }
    return owner;
  }
};

RunSeek::Party Output(const std::string& name, Log* log, bool begins = true, bool spared = false) {
  RunSeek::Party party;
  party.spared = spared;
  party.begin = [=](uint32_t sequence) -> absl::Status {
    log->push_back(name + " begins" + Under(sequence));
    return begins ? absl::OkStatus() : absl::DeadlineExceededError(name + " kept its old pictures");
  };
  return party;
}

void TestBegin() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  SeekSteps steps(side.Owner(), &outputs);
  // The pictures alone.
  {
    Sources sources = Pictures();
    auto peer = MakePeer("pictures", &log);
    Expect(Feed(sources, "src", *peer), "the stand-in's pictures were not linked");
    const int before = References(peer->pad);
    {
      SeekRecord record;
      Asked asked;
      complained.clear();
      Expect(steps.Begin(sources.get(), Skips, &asked, &record), "a source that feeds its pictures was refused");
      Expect(Links(record) == "src:-1", "the pictures were recorded as " + Links(record));
      Expect(record.links.size() == 1 && record.links[0].peer == peer->pad, "the record does not hold the pad fed");
      Expect(References(peer->pad) == before + 1, "the record holds no reference of its own to the pad fed");
      Expect(asked.pads == std::vector<std::string>{"src"}, "the test of a pad was not asked once for the one pad");
      Expect(complained.empty(), "a seek that began said: " + complained);
    }
    Expect(References(peer->pad) == before, "the record did not release the pad it held");
    ExpectTold(log, {}, "the first step tells nobody anything");
    gst_object_unref(sources->bin);
    Drop(peer);
  }
  // A pad the application answers for is left out, linked or not; a pad that feeds nothing is no link.
  {
    Sources sources = Pictures();
    AddPad(sources, "bridge");
    AddPad(sources, "idle");
    auto pictures = MakePeer("pictures", &log);
    auto bridged = MakePeer("bridged", &log);
    Expect(Feed(sources, "src", *pictures) && Feed(sources, "bridge", *bridged), "the stand-in was not linked");
    const int before = References(bridged->pad);
    {
      SeekRecord record;
      Asked asked;
      asked.skipped = "bridge";
      Expect(steps.Begin(sources.get(), Skips, &asked, &record), "a pad the application answered for refused the seek");
      Expect(Links(record) == "src:-1", "with a pad left out the record is " + Links(record));
      Expect(References(bridged->pad) == before, "a pad that was left out is held");
      Expect(
          asked.pads == (std::vector<std::string>{"src", "bridge", "idle"}),
          "the test was not asked for each pad in turn");
    }
    // Without the answer the pad is one the source feeds through, and no AMD source has a second.
    {
      SeekRecord record;
      complained.clear();
      Expect(!steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "a second pad that feeds began a seek");
      Expect(
          complained == "Source seek found the cameras' source feeding through bridge, which carries no pictures\n",
          "a second pad that feeds said: " + complained);
      Expect(Links(record) == "src:-1 bridge:-1", "what a refused seek found was recorded as " + Links(record));
      Expect(References(bridged->pad) == before + 1, "a refused seek's record does not hold what it found");
    }
    Expect(References(bridged->pad) == before, "a refused seek's record did not release what it held");
    // No test of a pad at all: every pad counts.
    {
      SeekRecord record;
      Expect(!steps.Begin(sources.get(), nullptr, nullptr, &record), "a seek with no test of a pad left a pad out");
    }
    gst_object_unref(sources->bin);
    Drop(pictures);
    Drop(bridged);
  }
  // A source that feeds nothing.
  {
    Sources sources = Pictures();
    SeekRecord record;
    complained.clear();
    Expect(!steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "a source that feeds nothing began a seek");
    Expect(record.links.empty(), "a source that feeds nothing left a record");
    Expect(
        complained == "Source seek found that the cameras' source feeds nothing\n",
        "a source that feeds nothing said: " + complained);
    gst_object_unref(sources->bin);
  }
  // A bin whose sources were never made.
  {
    Sources sources;
    SeekRecord record;
    complained.clear();
    Expect(!steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "sources that were never made began a seek");
    Expect(record.links.empty(), "sources that were never made left a record");
    Expect(
        complained == "Source seek found no cameras' source to replace\n",
        "sources that were never made said: " + complained);
  }
}

void TestFlushAndStop() {
  Log log;
  Side side{&log};
  // What is told, and in which order.
  {
    RunSeek outputs;
    outputs.Join(Output("first output", &log));
    outputs.Join(Output("second output", &log));
    SeekSteps steps(side.Owner(), &outputs);
    Expect(steps.sequence() == GST_SEQNUM_INVALID, "steps that flushed nothing have a number");
    Sources sources = Pictures();
    // A pipeline unlinks what it takes: the element is the pipeline's before it feeds anything.
    GstElement* pipeline = gst_pipeline_new(nullptr);
    gst_bin_add(GST_BIN(pipeline), sources->bin);
    auto pictures = MakePeer("pictures", &log);
    Expect(Feed(sources, "src", *pictures), "the stand-in was not linked");
    SeekRecord record;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    complained.clear();
    steps.Flush(sources.get(), record);
    const guint32 number = steps.sequence();
    Expect(number != GST_SEQNUM_INVALID, "the flush has no number");
    ExpectTold(
        log,
        {"first output begins" + Under(number),
         "second output begins" + Under(number),
         "pictures flush-start" + Under(number),
         "interrupt"},
        "the flush: the outputs, then the pad fed, then the source's waits, all under one number");
    Expect(outputs.UnderWay() && outputs.Sequence() == number, "a seek is not under way under the flush's number");
    Expect(complained.empty(), "a flush that every output began said: " + complained);

    // Once the pipeline is paused the element stops.
    Expect(
        gst_element_set_state(pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS &&
            StateOf(sources->bin) == GST_STATE_READY,
        "the stand-in did not reach READY");
    Expect(steps.Stop(sources.get()), "a source that stopped was reported as not stopped");
    Expect(StateOf(sources->bin) == GST_STATE_NULL, "the source did not go to NULL");
    ExpectTold(log, {}, "the stop tells nobody anything");
    Expect(complained.empty(), "a stop said: " + complained);

    // The next seek has a number of its own, which a first step forgets until the flush makes one.
    SeekRecord next;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &next), "the stand-in was refused a second time");
    Expect(steps.sequence() == GST_SEQNUM_INVALID, "a seek that began kept the number of the one before");
    steps.Flush(sources.get(), next);
    Expect(steps.sequence() != number && steps.sequence() != GST_SEQNUM_INVALID, "two seeks share a number");
    log.clear();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
    Drop(pictures);
  }
  // An output the run does not go on without cannot begin: said once, the flush is made all the same,
  // and the stop fails for it without touching the element.
  {
    RunSeek outputs;
    outputs.Join(Output("stuck output", &log, false));
    outputs.Join(Output("sound output", &log));
    SeekSteps steps(side.Owner(), &outputs);
    Sources sources = Pictures();
    GstElement* pipeline = gst_pipeline_new(nullptr);
    gst_bin_add(GST_BIN(pipeline), sources->bin);
    auto pictures = MakePeer("pictures", &log);
    Expect(Feed(sources, "src", *pictures), "the stand-in was not linked");
    gst_element_set_state(pipeline, GST_STATE_READY);
    SeekRecord record;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    complained.clear();
    steps.Flush(sources.get(), record);
    const guint32 number = steps.sequence();
    Expect(
        complained == "Source seek could not begin at the run's outputs: stuck output kept its old pictures\n",
        "an output that could not begin said: " + complained);
    ExpectTold(
        log,
        {"stuck output begins" + Under(number),
         "sound output begins" + Under(number),
         "pictures flush-start" + Under(number),
         "interrupt"},
        "a flush an output could not begin");
    complained.clear();
    Expect(!steps.Stop(sources.get()), "the stop did not fail for an output that could not begin the seek");
    Expect(StateOf(sources->bin) == GST_STATE_READY, "a stop that failed for an output stopped the source");
    Expect(complained.empty(), "the failure was said a second time: " + complained);
    // The next seek begins anew: what the outputs answered at the one before is forgotten.
    // The pad the sources feed still flushes, because the seek that failed never ended its flush: GStreamer
    // hands such a pad no second start.
    SeekRecord next;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &next), "the stand-in was refused a second time");
    steps.Flush(sources.get(), next);
    ExpectTold(
        log,
        {"sound output begins" + Under(steps.sequence()), "interrupt"},
        "the next flush, without the output that failed");
    Expect(steps.Stop(sources.get()), "the next seek's stop failed for the seek before");
    // And it is forgotten from the first step on, not only where the flush asks the outputs again: a stop
    // straight behind a first step, which the application's order does not have, does not fail by it.
    outputs.Join(Output("late output", &log, false));
    SeekRecord failed, anew;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &failed), "the stand-in was refused a third time");
    steps.Flush(sources.get(), failed);
    Expect(!steps.Stop(sources.get()), "the stop did not fail for the output that joined and could not begin");
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &anew), "the stand-in was refused a fourth time");
    complained.clear();
    Expect(steps.Stop(sources.get()), "a seek's first step kept the answer of the seek before");
    Expect(complained.empty(), "a stop behind a first step said: " + complained);
    log.clear();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
    Drop(pictures);
  }
  // An output the run goes on without cannot begin: nothing is said here, and the stop is made.
  {
    RunSeek outputs;
    outputs.Join(Output("spared output", &log, false, true));
    SeekSteps steps(side.Owner(), &outputs);
    Sources sources = Pictures();
    auto pictures = MakePeer("pictures", &log);
    Expect(Feed(sources, "src", *pictures), "the stand-in was not linked");
    SeekRecord record;
    Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    complained.clear();
    steps.Flush(sources.get(), record);
    Expect(complained.empty(), "a spared output's failure was said by the step: " + complained);
    Expect(steps.Stop(sources.get()), "the stop failed for an output the run goes on without");
    log.clear();
    gst_object_unref(sources->bin);
    Drop(pictures);
  }
  // A flush with no output and nothing recorded still ends the source's waits.
  {
    RunSeek outputs;
    SeekSteps steps(side.Owner(), &outputs);
    Sources sources;
    SeekRecord record;
    steps.Flush(sources.get(), record);
    ExpectTold(log, {"interrupt of no element"}, "a flush of sources that feed nothing");
    complained.clear();
    Expect(!steps.Stop(sources.get()), "sources that were never made were reported stopped");
    Expect(complained == "Source seek could not stop the cameras' source\n", "no source to stop said: " + complained);
  }
  // A source that will not stop.
  {
    RunSeek outputs;
    SeekSteps steps(side.Owner(), &outputs);
    Sources sources = Pictures();
    gst_bin_add(GST_BIN(sources->bin), GST_ELEMENT(g_object_new(keeps_running_get_type(), nullptr)));
    Expect(
        gst_element_set_state(sources->bin, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
        "the stand-in that keeps running did not reach READY");
    refuses_null = true;
    complained.clear();
    Expect(!steps.Stop(sources.get()), "a source that did not stop was reported stopped");
    Expect(
        complained == "Source seek could not stop the cameras' source\n",
        "a source that did not stop said: " + complained);
    refuses_null = false;
    gst_element_set_state(sources->bin, GST_STATE_NULL);
    gst_object_unref(sources->bin);
  }
}

void TestUnlink() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  SeekSteps steps(side.Owner(), &outputs);
  Sources sources = Pictures();
  auto pictures = MakePeer("pictures", &log);
  Expect(Feed(sources, "src", *pictures), "the stand-in was not linked");
  SeekRecord record;
  Expect(steps.Begin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
  // A pad the source no longer has is passed over.
  auto gone = MakePeer("gone", &log);
  record.links.push_back({"no-such-pad", GST_PAD(gst_object_ref(gone->pad)), -1});
  GstPad* fed = gst_element_get_static_pad(sources->bin, "src");
  const int fed_before = References(fed);
  steps.Unlink(sources.get(), record);
  Expect(References(fed) == fed_before, "the unlink kept a reference to the source's pad");
  gst_object_unref(fed);
  Expect(!gst_pad_is_linked(pictures->pad), "the pictures still feed their pad");
  Expect(record.links.size() == 2, "unlinking changed the record");
  ExpectTold(log, {}, "the unlink tells nobody anything");
  // Sources that were never made have nothing to unlink.
  Sources none;
  steps.Unlink(none.get(), record);
  gst_object_unref(sources->bin);
  Drop(pictures);
  record.links.clear();
  Drop(gone);
}

void TestRemove() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  SeekSteps steps(side.Owner(), &outputs);
  auto zeros = std::make_unique<NvDsSrcParentBin>();
  // A source the pipeline holds.
  {
    Sources sources = Pictures();
    sources->num_bins = 2;
    sources->has_uri_playlist = TRUE;
    sources->uri_playlist_exact_pairing_enabled = TRUE;
    sources->lossless_nvstreammux = TRUE;
    sources->uri_playlist_initial_offsets_configured = TRUE;
    sources->uri_playlist_frame_limit = 90;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    GstElement* bin = GST_ELEMENT(gst_object_ref(sources->bin));
    gst_bin_add(GST_BIN(pipeline), sources->bin);
    complained.clear();
    Expect(steps.Remove(sources.get(), pipeline), "a source of the pipeline was not removed");
    Expect(GST_OBJECT_PARENT(bin) == nullptr, "the pipeline still holds the source");
    Expect(GST_BIN_NUMCHILDREN(pipeline) == 0, "the pipeline still counts the source");
    ExpectTold(log, {"release out of its pipeline"}, "the side lets go once the pipeline has given the element up");
    Expect(std::memcmp(sources.get(), zeros.get(), sizeof *zeros) == 0, "the removed source's record is not zeros");
    Expect(complained.empty(), "a removal said: " + complained);
    gst_object_unref(bin);
    gst_object_unref(pipeline);
  }
  // A source another pipeline holds is not this pipeline's to give up.
  {
    Sources sources = Pictures();
    sources->num_bins = 2;
    GstElement* holder = gst_pipeline_new(nullptr);
    GstElement* other = gst_pipeline_new(nullptr);
    GstElement* bin = sources->bin;
    gst_bin_add(GST_BIN(holder), sources->bin);
    complained.clear();
    const int told_off = logged;
    Expect(!steps.Remove(sources.get(), other), "a pipeline gave up a source it does not hold");
    Expect(logged == told_off, "the step asked a pipeline for a source that pipeline does not hold");
    Expect(sources->bin == bin && sources->num_bins == 2, "a source that was not removed lost its record");
    Expect(GST_OBJECT_PARENT(bin) == GST_OBJECT(holder), "the source left the pipeline that holds it");
    ExpectTold(log, {}, "nothing is let go of a source that was not removed");
    Expect(
        complained == "Source seek could not take the cameras' source out of its pipeline\n",
        "a removal that failed said: " + complained);
    gst_object_unref(holder);
    gst_object_unref(other);
  }
  // Sources that were never made.
  {
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    Expect(!steps.Remove(sources.get(), pipeline), "sources that were never made were removed");
    ExpectTold(log, {}, "nothing is let go of sources that were never made");
    gst_object_unref(pipeline);
  }
}

guint BatchSize(GstElement* mux) {
  guint size = 0;
  g_object_get(mux, "batch-size", &size, nullptr);
  return size;
}

void TestCreateAndConfigure() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  SeekSteps steps(side.Owner(), &outputs);
  Expect(register_hstream_lossless_nvstreammux(), "the mux both backends build did not register");
  side.mux = GST_ELEMENT(gst_object_ref_sink(Make("hstreamlosslessmux")));
  NvDsSourceConfig configs[2] = {};
  // New sources are made by the sources' side from what the launch counts, and the pipeline takes them,
  // stopped.
  {
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    complained.clear();
    Expect(steps.Create(sources.get(), pipeline, 2, configs), "sources were not made");
    ExpectTold(log, {"make"}, "the side is asked to make the sources");
    Expect(side.count == 2 && side.configs == configs, "the side was not handed the launch's configurations");
    Expect(
        sources->bin == side.made && GST_OBJECT_PARENT(sources->bin) == GST_OBJECT(pipeline),
        "the pipeline did not take them");
    Expect(StateOf(sources->bin) == GST_STATE_NULL, "the sources made are not stopped");
    Expect(complained.empty(), "a making said: " + complained);

    // The launch's settings for the mux are given where the launch had settings.
    const guint unset = BatchSize(sources->streammux);
    NvDsStreammuxConfig mux{};
    mux.batch_size = unset + 5;
    Expect(steps.Configure(sources.get(), &mux), "sources of a launch without mux settings were not configured");
    Expect(BatchSize(sources->streammux) == unset, "settings the launch did not give were applied");
    mux.is_parsed = TRUE;
    Expect(steps.Configure(sources.get(), &mux), "sources of a launch with mux settings were not configured");
    Expect(BatchSize(sources->streammux) == unset + 5, "the launch's settings were not applied");
    ExpectTold(log, {}, "the settings tell nobody anything");

    // A pipeline that still has a source of that name does not take a second one. The side keeps what it
    // made: nothing is let go.
    Sources second;
    complained.clear();
    Expect(!steps.Create(second.get(), pipeline, 2, configs), "a pipeline took a second source");
    Expect(GST_BIN_NUMCHILDREN(pipeline) == 1, "the pipeline holds the source it turned down");
    Expect(
        second->bin == side.made && second->bin != sources->bin,
        "the source that was turned down is not kept in its bin");
    ExpectTold(log, {"make"}, "a making the pipeline turned down");
    Expect(
        complained == "Source seek could not put the new cameras' source into its pipeline\n",
        "a source the pipeline turned down said: " + complained);
    gst_object_unref(second->bin);
    gst_object_unref(sources->bin);
    gst_object_unref(pipeline);
  }
  // A side that says it made the sources and names none: the step says so, and asks the pipeline to take
  // nothing.
  {
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    side.names_none = true;
    complained.clear();
    const int told_off = logged;
    Expect(!steps.Create(sources.get(), pipeline, 2, configs), "sources that were not named were put in a pipeline");
    Expect(logged == told_off, "the step handed the pipeline no element to take");
    Expect(
        complained == "Source seek could not put the new cameras' source into its pipeline\n",
        "a making that named no source said: " + complained);
    Expect(GST_BIN_NUMCHILDREN(pipeline) == 0, "the pipeline took something");
    ExpectTold(log, {"make"}, "a making that named no source");
    side.names_none = false;
    gst_object_unref(pipeline);
  }
  // Sources the side cannot make: the side says why, the step says nothing and the pipeline takes nothing.
  {
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    side.cannot_make = true;
    complained.clear();
    Expect(!steps.Create(sources.get(), pipeline, 2, configs), "sources were made that cannot be");
    Expect(GST_BIN_NUMCHILDREN(pipeline) == 0, "the pipeline took sources that were not made");
    Expect(complained.empty(), "the step spoke for the side: " + complained);
    ExpectTold(log, {"make"}, "a making that failed");
    side.cannot_make = false;
    gst_object_unref(pipeline);
  }
  gst_object_unref(side.mux);
}

void TestLink() {
  Log log;
  Side side{&log};
  // The new element feeds the pad of the record, which is then told that the flush is over, and the
  // outputs after it.
  {
    RunSeek outputs;
    const uint64_t output = outputs.Join(Output("output", &log));
    SeekSteps steps(side.Owner(), &outputs);
    Sources old = Pictures();
    auto pictures = MakePeer("pictures", &log);
    Expect(Feed(old, "src", *pictures), "the stand-in was not linked");
    SeekRecord record;
    Expect(steps.Begin(old.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    steps.Flush(old.get(), record);
    const guint32 number = steps.sequence();
    steps.Unlink(old.get(), record);
    log.clear();
    Expect(!outputs.TakeFirst(output), "an output is owed a first picture before the flush is over");
    Sources sources = Pictures();
    const int before = References(pictures->pad);
    GstPad* ours = gst_element_get_static_pad(sources->bin, "src");
    const int ours_before = References(ours);
    complained.clear();
    Expect(steps.Link(sources.get(), record), "the new source was not linked to what the old one fed");
    Expect(References(pictures->pad) == before, "linking kept a reference to the pictures' pad");
    Expect(References(ours) == ours_before, "linking kept a reference to the new source's pad");
    GstPad* fed = gst_pad_get_peer(pictures->pad);
    Expect(fed && fed == ours, "the pad of the record is not fed by the new source");
    if (fed)
      gst_object_unref(fed);
    gst_object_unref(ours);
    ExpectTold(
        log,
        {"pictures flush-stop reset preserve linked" + Under(number)},
        "the flush's end: the running time starts again, the camera stays, the link is made first, and the "
        "number is the flush's");
    Expect(
        outputs.TakeFirst(output) && !outputs.TakeFirst(output),
        "the output is not owed one first picture once the flush is over");
    Expect(complained.empty(), "a link said: " + complained);
    gst_object_unref(old->bin);
    gst_object_unref(sources->bin);
    Drop(pictures);
  }
  // Each way the step fails, and that it stops there: the outputs are not told that the flush is over.
  struct Failure {
    const char* what;
    bool no_pad;
    bool pad_is_fed;
    bool refuses;
    std::string says;
  };
  const Failure cases[] = {
      {"a new source without the pad", true, false, false, "Source seek could not restore link src\n"},
      {"a pad of the record that something feeds already",
       false,
       true,
       false,
       "Source seek could not restore link src\n"},
      {"a pad that turns the flush's end down", false, false, true, "Source seek flush was rejected by link src\n"},
  };
  for (const Failure& failure : cases) {
    const std::string what = failure.what;
    RunSeek outputs;
    const uint64_t output = outputs.Join(Output("output", &log));
    SeekSteps steps(side.Owner(), &outputs);
    Sources old = Pictures();
    auto pictures = MakePeer("pictures", &log);
    pictures->refuses_flush_stop = failure.refuses;
    Expect(Feed(old, "src", *pictures), "the stand-in was not linked");
    SeekRecord record;
    Expect(steps.Begin(old.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    steps.Flush(old.get(), record);
    const guint32 number = steps.sequence();
    if (!failure.pad_is_fed)
      steps.Unlink(old.get(), record);
    log.clear();
    Sources sources;
    sources->bin = failure.no_pad ? gst_bin_new("multi_src_bin") : PicturesElement();
    complained.clear();
    const int told_off = logged;
    Expect(!steps.Link(sources.get(), record), "linking did not fail: " + what);
    Expect(logged == told_off, "linking that failed handed GStreamer what it refuses: " + what);
    Expect(complained == failure.says, "linking that failed (" + what + ") said: " + complained);
    if (failure.refuses)
      ExpectTold(log, {"pictures flush-stop reset preserve linked" + Under(number)}, what);
    else
      ExpectTold(log, {}, "the flush's end was sent though the link was not made: " + what);
    Expect(!outputs.TakeFirst(output), "the outputs were told that the flush is over: " + what);
    gst_object_unref(old->bin);
    gst_object_unref(sources->bin);
    Drop(pictures);
  }
  // Sources that were never made feed nothing.
  {
    RunSeek outputs;
    SeekSteps steps(side.Owner(), &outputs);
    Sources old = Pictures();
    auto pictures = MakePeer("pictures", &log);
    Expect(Feed(old, "src", *pictures), "the stand-in was not linked");
    SeekRecord record;
    Expect(steps.Begin(old.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
    Sources none;
    complained.clear();
    const int told_off = logged;
    Expect(!steps.Link(none.get(), record), "sources that were never made were linked");
    Expect(logged == told_off, "a link of sources that were never made asked GStreamer for a pad of no element");
    Expect(complained == "Source seek could not restore link src\n", "no source to link said: " + complained);
    gst_object_unref(old->bin);
    Drop(pictures);
  }
  // A link without a flush before it, which the application's order does not have: the end is sent
  // under a number of its own.
  {
    RunSeek outputs;
    SeekSteps steps(side.Owner(), &outputs);
    Sources sources = Pictures();
    auto pictures = MakePeer("pictures", &log);
    SeekRecord record;
    record.links.push_back({"src", GST_PAD(gst_object_ref(pictures->pad)), -1});
    log.clear();
    const int told_off = logged;
    Expect(steps.Link(sources.get(), record), "a link without a flush before it failed");
    Expect(logged == told_off, "a link without a flush before it gave the flush's end a number that is none");
    Expect(
        log.size() == 1 && log[0].rfind("pictures flush-stop reset preserve linked under ", 0) == 0,
        "a link without a flush before it told " + Told(log));
    log.clear();
    gst_object_unref(sources->bin);
    record.links.clear();
    Drop(pictures);
  }
}

// The application message on a pipeline's bus that says the sources' start can be asked for, if one is there.
bool StartCanBeAskedFor(GstElement* pipeline, GstElement* from) {
  GstBus* bus = gst_element_get_bus(pipeline);
  bool found = false;
  while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_APPLICATION)) {
    found = found ||
        (gst_message_has_name(message, "hstream-uri-playlist-initial-seek-ready") &&
         GST_MESSAGE_SRC(message) == GST_OBJECT(from));
    gst_message_unref(message);
  }
  gst_object_unref(bus);
  return found;
}

// A pipeline in READY that holds the sources' element, which has not followed it: the element is still
// stopped, as a new source is before its start.
GstElement* ReadyPipelineOf(Sources& sources) {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  gst_bin_add(GST_BIN(pipeline), sources->bin);
  gst_element_set_locked_state(sources->bin, TRUE);
  Expect(
      gst_element_set_state(pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "a stand-in's pipeline did not reach READY");
  gst_element_set_locked_state(sources->bin, FALSE);
  return pipeline;
}

void TestStart() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  SeekSteps steps(side.Owner(), &outputs);
  Sources sources = Pictures();
  complained.clear();
  Expect(!steps.Start(sources.get()), "a source in no pipeline was reported started");
  Expect(
      complained == "Source seek could not start the new cameras' source\n",
      "a source in no pipeline said: " + complained);
  GstElement* pipeline = gst_pipeline_new(nullptr);
  gst_bin_add(GST_BIN(pipeline), sources->bin);
  gst_element_set_locked_state(sources->bin, TRUE);
  Expect(
      gst_element_set_state(pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "the stand-in's pipeline did not reach READY");
  gst_element_set_locked_state(sources->bin, FALSE);
  Expect(StateOf(sources->bin) == GST_STATE_NULL, "the stand-in followed its pipeline by itself");
  Expect(!StartCanBeAskedFor(pipeline, sources->bin), "the message was said before the start");
  complained.clear();
  Expect(steps.Start(sources.get()), "a source of a pipeline was not started");
  Expect(StateOf(sources->bin) == GST_STATE_READY, "the source did not take its pipeline's state");
  Expect(StartCanBeAskedFor(pipeline, sources->bin), "the pipeline's bus was not told that the start can be asked for");
  Expect(complained.empty(), "a start said: " + complained);
  // The side is asked once whether the source is ready, when the element has taken its pipeline's state.
  ExpectTold(log, {"ready in READY"}, "the start asks the side whether the started source is ready");
  // A source that is not ready in the side's time: the step fails with what the side says did not stand,
  // and the bus is not told that a start can be asked for.
  {
    Log late;
    Side slow{&late};
    slow.not_ready = "its reader was not made and at its place within 7 ms";
    SeekSteps waiting(slow.Owner(), &outputs);
    Sources second = Pictures();
    GstElement* own = ReadyPipelineOf(second);
    complained.clear();
    Expect(!waiting.Start(second.get()), "a source that was not ready in time was reported started");
    Expect(
        complained ==
            "Source seek's new cameras' source is not ready: its reader was not made and at its place within 7 "
            "ms\n",
        "a source that was not ready in time said: " + complained);
    Expect(StateOf(second->bin) == GST_STATE_READY, "the source that was not ready was not started first");
    Expect(!StartCanBeAskedFor(own, second->bin), "the bus was told of a source that is not ready");
    ExpectTold(late, {"ready in READY"}, "a source that is not ready was asked for once");
    gst_element_set_state(own, GST_STATE_NULL);
    gst_object_unref(own);
  }
  // A side that gives no such question is not waited for: the start is the element's state and the word
  // on the bus.
  {
    Log none_asked;
    Side plain{&none_asked};
    plain.asks_nothing = true;
    SeekSteps unasked(plain.Owner(), &outputs);
    Sources third = Pictures();
    GstElement* own = ReadyPipelineOf(third);
    complained.clear();
    Expect(unasked.Start(third.get()), "a source of a side that asks nothing was not started");
    Expect(StartCanBeAskedFor(own, third->bin), "the bus was not told of a source nothing is asked of");
    Expect(complained.empty(), "a start with nothing asked said: " + complained);
    ExpectTold(none_asked, {}, "a side that gives no question was asked one");
    gst_element_set_state(own, GST_STATE_NULL);
    gst_object_unref(own);
  }
  // Sources that were never made.
  Sources none;
  complained.clear();
  Expect(!steps.Start(none.get()), "sources that were never made were started");
  Expect(
      complained == "Source seek could not start the new cameras' source\n", "no source to start said: " + complained);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}

// The nine steps in the application's order over one pipeline, twice: what is told to whom, in order, and
// what stands afterwards.
void TestAWholeSeek() {
  Log log;
  Side side{&log};
  RunSeek outputs;
  const uint64_t output = outputs.Join(Output("output", &log));
  SeekSteps steps(side.Owner(), &outputs);
  GstElement* pipeline = gst_pipeline_new(nullptr);
  Sources sources = Pictures();
  GstElement* first = GST_ELEMENT(gst_object_ref(sources->bin));
  gst_bin_add(GST_BIN(pipeline), sources->bin);
  auto pictures = MakePeer("pictures", &log);
  Expect(Feed(sources, "src", *pictures), "the stand-in was not linked");
  Expect(
      gst_element_set_state(pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS, "the pipeline did not reach READY");
  NvDsSourceConfig configs[2] = {};
  NvDsStreammuxConfig mux{};
  guint32 last = GST_SEQNUM_INVALID;
  for (int seek = 0; seek < 2; ++seek) {
    const std::string which = seek ? "the second seek" : "the first seek";
    GstElement* old = sources->bin;
    complained.clear();
    {
      SeekRecord record;
      bool went = steps.Begin(sources.get(), SkipsNothing, nullptr, &record);
      steps.Flush(sources.get(), record);
      went = went && steps.Stop(sources.get());
      steps.Unlink(sources.get(), record);
      went = went && steps.Remove(sources.get(), pipeline) && steps.Create(sources.get(), pipeline, 2, configs) &&
          steps.Configure(sources.get(), &mux) && steps.Link(sources.get(), record) && steps.Start(sources.get());
      Expect(went, which + " did not go through its nine steps: " + complained);
    }
    const guint32 number = steps.sequence();
    Expect(number != GST_SEQNUM_INVALID && number != last, which + " has no number of its own");
    last = number;
    ExpectTold(
        log,
        {"output begins" + Under(number),
         "pictures flush-start" + Under(number),
         "interrupt",
         "release out of its pipeline",
         "make",
         "pictures flush-stop reset preserve linked" + Under(number),
         "ready in READY"},
        which);
    Expect(sources->bin == side.made && sources->bin != old, which + ": the bin does not name the new element");
    Expect(
        GST_OBJECT_PARENT(sources->bin) == GST_OBJECT(pipeline) && GST_BIN_NUMCHILDREN(pipeline) == 1,
        which + ": the pipeline does not hold the new element alone");
    Expect(StateOf(sources->bin) == GST_STATE_READY, which + ": the new element did not take its pipeline's state");
    Expect(
        StartCanBeAskedFor(pipeline, sources->bin), which + ": the bus was not told that the start can be asked for");
    Expect(
        outputs.TakeFirst(output) && !outputs.TakeFirst(output), which + ": the output is not owed one first picture");
    Expect(outputs.UnderWay(), which + ": the steps ended the seek, which is the sources' side's to end");
    Expect(complained.empty(), which + " said: " + complained);
    outputs.End();
    // What the side made stands in the pipeline; its own reference goes here, as a side lets it go.
    gst_object_unref(side.made);
  }
  Expect(References(first) == 1, "the first element is still held by more than the test");
  gst_object_unref(first);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  Drop(pictures);
}
} // namespace

int main(int argc, char** argv) {
  // A step that never returns ends the test here, not at the suite's time limit.
  alarm(120);
  g_log_set_writer_func(CountLogged, nullptr, nullptr);
  gst_init(&argc, &argv);
  g_set_printerr_handler(Complain);
  // A case that asks GStreamer for nothing it refuses is told nothing by GLib's log.
  const auto quiet = [](const char* name, void (*body)()) {
    const int before = logged;
    body();
    Expect(
        logged == before,
        std::string(name) + " was told off by GStreamer " + std::to_string(logged - before) + " times");
  };
  quiet("what the sources feed", TestBegin);
  quiet("the flush and the stop", TestFlushAndStop);
  quiet("the unlink", TestUnlink);
  quiet("the removal", TestRemove);
  TestCreateAndConfigure();
  TestLink();
  quiet("the start", TestStart);
  quiet("a whole seek", TestAWholeSeek);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
