#include "PreviewQueueTask.h"

namespace {

constexpr char kDesktopQueue[] = "hstream-desktop-preview-queue";

// A shared GLib worker can outlive both gst_task_join() and the pipeline.
// The GLX driver has thread-local destructors that must finish before the
// CLI exits. Give each desktop queue one joinable thread for its task.
struct DesktopTaskPool {
  GstTaskPool parent;
};
struct DesktopTaskPoolClass {
  GstTaskPoolClass parent;
};
G_DEFINE_TYPE(DesktopTaskPool, desktop_task_pool, GST_TYPE_TASK_POOL)

struct Work {
  GstTaskPoolFunction run;
  gpointer data;
};

gpointer run_task(gpointer data) {
  const Work work = *static_cast<Work*>(data);
  g_free(data);
  work.run(work.data);
  return nullptr;
}

gpointer launch(GstTaskPool*, GstTaskPoolFunction run, gpointer data, GError** error) {
  auto* work = g_new(Work, 1);
  *work = {run, data};
  GThread* thread = g_thread_try_new("desktop-preview", run_task, work, error);
  if (!thread)
    g_free(work);
  return thread;
}

void desktop_task_pool_class_init(DesktopTaskPoolClass* klass) {
  auto* pool = GST_TASK_POOL_CLASS(klass);
  pool->prepare = [](GstTaskPool*, GError**) {};
  pool->cleanup = [](GstTaskPool*) {};
  pool->push = launch;
  pool->join = [](GstTaskPool*, gpointer handle) { g_thread_join(static_cast<GThread*>(handle)); };
#if GST_CHECK_VERSION(1, 20, 0)
  pool->dispose_handle = [](GstTaskPool*, gpointer handle) { g_thread_unref(static_cast<GThread*>(handle)); };
#endif
}

void desktop_task_pool_init(DesktopTaskPool*) {}

} // namespace

namespace hm::preview {

void MarkDesktopQueue(GstElement* queue) {
  g_object_set_data(G_OBJECT(queue), kDesktopQueue, GINT_TO_POINTER(1));
}

void ConfigureDesktopTask(GstMessage* message) {
  if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_STREAM_STATUS)
    return;
  GstStreamStatusType type;
  GstElement* owner = nullptr;
  gst_message_parse_stream_status(message, &type, &owner);
  if (type != GST_STREAM_STATUS_TYPE_CREATE || !owner || !g_object_get_data(G_OBJECT(owner), kDesktopQueue))
    return;
  const GValue* object = gst_message_get_stream_status_object(message);
  if (!object || !G_VALUE_HOLDS(object, GST_TYPE_TASK))
    return;
  auto* pool = GST_TASK_POOL(g_object_new(desktop_task_pool_get_type(), nullptr));
  gst_task_set_pool(GST_TASK(g_value_get_object(object)), pool);
  gst_object_unref(pool);
}

} // namespace hm::preview
