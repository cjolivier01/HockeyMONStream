// manages_its_own_window() of PipelineApp.cpp takes a sink that has no factory for one that is given a window,
// before it asks the factory table which sink makes its own. The application's own sinks all come from a
// factory, so no launch reaches that; the command that gives a render sink its window does, on a context
// whose sink is a stand-in made with g_object_new: an element that has the overlay interface and no factory.
// Such a sink takes the window. Stand-in elements, no graph.
// An application that read a factory's name where there is no factory would end by a signal, so the checks
// run in a child process: its end by a signal is a failed check of this test, and it writes no core.
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include <gst/video/videooverlay.h>

#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <iostream>
#include <memory>

namespace {

int failures = 0;

void Expect(bool value, const char* what) {
  if (value)
    return;
  std::cerr << "FAILED: " << what << '\n';
  ++failures;
}

struct OverlaySink {
  GstElement parent;
  guintptr handle;
  guint handles;
  guint exposed;
};
struct OverlaySinkClass {
  GstElementClass parent;
};

void overlay_sink_set_window_handle(GstVideoOverlay* overlay, guintptr handle) {
  auto* sink = reinterpret_cast<OverlaySink*>(overlay);
  sink->handle = handle;
  ++sink->handles;
}

void overlay_sink_expose(GstVideoOverlay* overlay) {
  ++reinterpret_cast<OverlaySink*>(overlay)->exposed;
}

void overlay_sink_interface_init(GstVideoOverlayInterface* interface) {
  interface->set_window_handle = overlay_sink_set_window_handle;
  interface->expose = overlay_sink_expose;
}

G_DEFINE_TYPE_WITH_CODE(
    OverlaySink,
    overlay_sink,
    GST_TYPE_ELEMENT,
    G_IMPLEMENT_INTERFACE(GST_TYPE_VIDEO_OVERLAY, overlay_sink_interface_init))

// The command reads the sink's last sample after it gave the window: the stand-in has none.
void overlay_sink_get_property(GObject*, guint, GValue* value, GParamSpec*) {
  g_value_set_boxed(value, nullptr);
}

void overlay_sink_class_init(OverlaySinkClass* type) {
  GObjectClass* object = G_OBJECT_CLASS(type);
  object->get_property = overlay_sink_get_property;
  g_object_class_install_property(
      object, 1, g_param_spec_boxed("last-sample", "last-sample", "last-sample", GST_TYPE_SAMPLE, G_PARAM_READABLE));
}

void overlay_sink_init(OverlaySink*) {}

} // namespace

// PipelineApp.h names the structs of its tests that reach the application's members. This program is not the
// tone controls' test; it takes that struct's name so that the application's header stays as it is.
struct PipelineToneControlsTestAccess {
  PipelineApplication application;
  std::shared_ptr<HmApp> context = std::make_shared<HmApp>("fixture", "", 0);

  void Run() {
    auto* sink =
        reinterpret_cast<OverlaySink*>(g_object_new(overlay_sink_get_type(), "name", "stand-in-sink", nullptr));
    gst_object_ref_sink(sink);
    Expect(GST_IS_VIDEO_OVERLAY(sink), "the stand-in has the overlay interface");
    Expect(gst_element_get_factory(GST_ELEMENT(sink)) == nullptr, "the stand-in has no factory");
    application.stage_app_contexts_[0] = {context};
    application.current_stage_ = 0;
    context->config.num_sink_sub_bins = 1;
    context->pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = GST_ELEMENT(sink);
    Expect(application.set_render_window_runtime(42), "a sink without a factory that takes a window was given none");
    Expect(sink->handles == 1 && sink->handle == 42, "the sink was not given the window once");
    Expect(sink->exposed == 1, "the sink was not exposed once");
    Expect(application.render_window_id_ == 42, "the application did not keep the window");
    context->pipeline.instance_bins[0].sink_bin.sub_bins[0].sink = nullptr;
    context->config.num_sink_sub_bins = 0;
    gst_object_unref(sink);
  }
};

int main(int argc, char** argv) {
  const pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_DUMPABLE, 0);
    gst_init(&argc, &argv);
    {
      PipelineToneControlsTestAccess test;
      test.Run();
    }
    if (failures)
      std::cerr << failures << " checks failed" << std::endl;
    _exit(failures ? 1 : 0);
  }
  int status = 0;
  if (child < 0 || waitpid(child, &status, 0) != child) {
    std::cerr << "FAILED: the checks' process could not be started or waited for\n";
    return 1;
  }
  if (WIFSIGNALED(status)) {
    std::cerr << "FAILED: giving a window to a sink without a factory ended the application by signal "
              << WTERMSIG(status) << '\n';
    return 1;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    return 1;
  std::cout << "a render sink without a factory takes the window\n";
  return 0;
}
