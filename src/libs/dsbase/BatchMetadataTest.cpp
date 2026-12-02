// What first-party code relies on from DeepStream's batch metadata, stream
// events and batch queries. The cases run against the SDK's own libraries on
// NVIDIA and against the library built from NVIDIA's published sources on AMD,
// so a difference between the two fails on the backend that differs.

#include <gst/gst.h>

#include <atomic>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "gst-nvevent.h"
#include "gst-nvquery.h"
#include "gstnvdsmeta.h"
#include "nvdsmeta.h"

namespace {
void require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct Payload {
  int value;
};
std::atomic<int> payload_copies{0};
std::atomic<int> payload_releases{0};

// Both receive the user-metadata record, not the payload.
gpointer copy_payload(gpointer data, gpointer) {
  ++payload_copies;
  return new Payload(*static_cast<Payload*>(static_cast<NvDsUserMeta*>(data)->user_meta_data));
}
void release_payload(gpointer data, gpointer) {
  ++payload_releases;
  auto* user = static_cast<NvDsUserMeta*>(data);
  delete static_cast<Payload*>(user->user_meta_data);
  user->user_meta_data = nullptr;
}

guint length(NvDsMetaList* list) {
  return g_list_length(list);
}

GstBuffer* buffer_with_batch(NvDsBatchMeta** batch) {
  GstBuffer* buffer = gst_buffer_new();
  *batch = nvds_create_batch_meta(2);
  require(*batch, "no batch metadata");
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, *batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  require(meta, "batch metadata was not attached");
  meta->meta_type = NVDS_BATCH_GST_META;
  (*batch)->max_frames_in_batch = 2;
  return buffer;
}

NvDsFrameMeta* add_frame(NvDsBatchMeta* batch, guint source, gint frame_number) {
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  require(frame, "no frame metadata");
  frame->pad_index = source;
  frame->source_id = source;
  frame->batch_id = batch->num_frames_in_batch;
  frame->frame_num = frame_number;
  frame->buf_pts = 40 * GST_MSECOND;
  nvds_add_frame_meta_to_batch(batch, frame);
  return frame;
}

NvDsUserMeta* add_payload(NvDsBatchMeta* batch, NvDsFrameMeta* frame, int value, bool copied) {
  NvDsUserMeta* user = nvds_acquire_user_meta_from_pool(batch);
  require(user, "no user metadata");
  user->user_meta_data = new Payload{value};
  user->base_meta.meta_type = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.PAYLOAD"));
  user->base_meta.copy_func = copied ? copy_payload : nullptr;
  user->base_meta.release_func = release_payload;
  nvds_add_user_meta_to_frame(frame, user);
  return user;
}

// A buffer owns its batch metadata, and the buffer's accessor finds it.
void attach() {
  NvDsBatchMeta* batch = nullptr;
  GstBuffer* buffer = buffer_with_batch(&batch);
  require(gst_buffer_get_nvds_batch_meta(buffer) == batch, "the buffer does not return its batch metadata");
  require(batch->num_frames_in_batch == 0 && !batch->frame_meta_list, "a new batch is not empty");
  add_frame(batch, 3, 11);
  add_frame(batch, 1, 12);
  require(batch->num_frames_in_batch == 2 && length(batch->frame_meta_list) == 2, "frames were not added");
  // Frames are appended: the stitcher reads them in the order they were added.
  require(nvds_get_nth_frame_meta(batch->frame_meta_list, 0)->source_id == 3, "frames are not in added order");
  require(nvds_get_nth_frame_meta(batch->frame_meta_list, 1)->source_id == 1, "frames are not in added order");
  gst_buffer_unref(buffer);
}

// gst_buffer_copy makes an independent deep copy: frames, objects with their
// parents, display text and user metadata that has a copy function.
enum class Copy { Buffer, Metadata, Writable };

void deep_copy(Copy method, bool release_source_first) {
  payload_copies = payload_releases = 0;
  NvDsBatchMeta* batch = nullptr;
  GstBuffer* buffer = buffer_with_batch(&batch);
  NvDsFrameMeta* frame = add_frame(batch, 5, 21);

  NvDsObjectMeta* parent = nvds_acquire_obj_meta_from_pool(batch);
  parent->class_id = 1;
  parent->object_id = UNTRACKED_OBJECT_ID;
  nvds_add_obj_meta_to_frame(frame, parent, nullptr);
  NvDsObjectMeta* child = nvds_acquire_obj_meta_from_pool(batch);
  child->class_id = 2;
  nvds_add_obj_meta_to_frame(frame, child, parent);
  // And a pair whose parent is added after its child.
  NvDsObjectMeta* early_child = nvds_acquire_obj_meta_from_pool(batch);
  early_child->class_id = 3;
  nvds_add_obj_meta_to_frame(frame, early_child, nullptr);
  NvDsObjectMeta* late_parent = nvds_acquire_obj_meta_from_pool(batch);
  late_parent->class_id = 4;
  nvds_add_obj_meta_to_frame(frame, late_parent, nullptr);
  early_child->parent = late_parent;
  require(frame->num_obj_meta == 4 && child->parent == parent, "objects were not added");
  // Objects are prepended: the list is in reverse order of adding.
  require(static_cast<NvDsObjectMeta*>(frame->obj_meta_list->data) == late_parent, "objects are not prepended");

  // A parent in an earlier frame is outside this frame's copy map.
  NvDsFrameMeta* second_frame = add_frame(batch, 6, 22);
  NvDsObjectMeta* cross_frame_child = nvds_acquire_obj_meta_from_pool(batch);
  nvds_add_obj_meta_to_frame(second_frame, cross_frame_child, parent);

  NvDsClassifierMeta* classifier = nvds_acquire_classifier_meta_from_pool(batch);
  classifier->unique_component_id = 17;
  NvDsLabelInfo* label = nvds_acquire_label_info_meta_from_pool(batch);
  label->label_id = 3;
  label->result_class_id = 7;
  label->result_prob = 0.75f;
  g_strlcpy(label->result_label, "jersey", sizeof(label->result_label));
  label->pResult_label = g_strdup("away jersey");
  nvds_add_label_info_meta_to_classifier(classifier, label);
  nvds_add_classifier_meta_to_object(parent, classifier);

  NvDsDisplayMeta* display = nvds_acquire_display_meta_from_pool(batch);
  display->num_labels = 1;
  display->text_params[0].display_text = g_strdup("offside");
  nvds_add_display_meta_to_frame(frame, display);

  add_payload(batch, frame, 7, true);
  add_payload(batch, frame, 8, false);
  require(length(frame->frame_user_meta_list) == 2, "user metadata was not added");

  gst_buffer_append_memory(buffer, gst_allocator_alloc(nullptr, 31, nullptr));
  GstBuffer* copy = nullptr;
  switch (method) {
    case Copy::Metadata:
      // Videoprep attaches metadata to an independently allocated output.
      copy = gst_buffer_new_allocate(nullptr, 13, nullptr);
      require(gst_buffer_copy_into(copy, buffer, GST_BUFFER_COPY_META, 0, -1), "could not copy metadata");
      require(gst_buffer_get_size(copy) == 13 &&
              gst_buffer_peek_memory(copy, 0) != gst_buffer_peek_memory(buffer, 0),
          "a metadata-only copy replaced the destination memory");
      break;
    case Copy::Writable:
      copy = gst_buffer_make_writable(gst_buffer_ref(buffer));
      break;
    case Copy::Buffer:
      copy = gst_buffer_copy(buffer);
      break;
  }
  NvDsBatchMeta* copied = gst_buffer_get_nvds_batch_meta(copy);
  require(copied && copied != batch, "the copy shares the source's batch metadata");
  require(copied->num_frames_in_batch == 2, "the copy lost a frame");
  NvDsFrameMeta* copied_frame = nvds_get_nth_frame_meta(copied->frame_meta_list, 0);
  require(copied_frame != frame && copied_frame->source_id == 5 && copied_frame->frame_num == 21 &&
          copied_frame->buf_pts == 40 * GST_MSECOND,
      "the copied frame differs");
  require(copied_frame->base_meta.batch_meta == copied, "the copied frame points at the source batch");

  // Objects are copied, in reverse order: the copy walks the list and prepends.
  require(copied_frame->num_obj_meta == 4 && length(copied_frame->obj_meta_list) == 4, "the copy lost objects");
  NvDsObjectMeta* copies[5] = {};
  for (NvDsMetaList* item = copied_frame->obj_meta_list; item; item = item->next) {
    auto* object = static_cast<NvDsObjectMeta*>(item->data);
    require(object->class_id >= 1 && object->class_id <= 4 && !copies[object->class_id], "an object was copied wrongly");
    copies[object->class_id] = object;
  }
  for (NvDsObjectMeta* source : {parent, child, early_child, late_parent})
    require(copies[source->class_id] && copies[source->class_id] != source, "objects were not copied");
  require(static_cast<NvDsObjectMeta*>(copied_frame->obj_meta_list->data) == copies[1], "the copy keeps the order");
  require(copies[1]->object_id == UNTRACKED_OBJECT_ID, "the copied object differs");
  // A parent is carried only when the copy has already reached it, that is
  // when it comes earlier in the list, which means it was added later. A
  // parent added before its child, as a detector adds them, is not carried.
  // Either way the copy never points into the source batch.
  require(copies[2]->parent == nullptr, "a parent added before its child was carried to the copy");
  require(copies[3]->parent == copies[4], "a parent added after its child was not carried to the copy");

  auto* second_copy = nvds_get_nth_frame_meta(copied->frame_meta_list, 1);
  require(second_copy && second_copy->source_id == 6 && length(second_copy->obj_meta_list) == 1,
      "the copy lost the second frame's object");
  require(static_cast<NvDsObjectMeta*>(second_copy->obj_meta_list->data)->parent == nullptr,
      "a parent from another frame was carried to the copy");

  require(length(copies[1]->classifier_meta_list) == 1, "the copy lost the classifier");
  auto* classifier_copy = static_cast<NvDsClassifierMeta*>(copies[1]->classifier_meta_list->data);
  require(classifier_copy != classifier && classifier_copy->base_meta.batch_meta == copied &&
          classifier_copy->unique_component_id == 17 && classifier_copy->num_labels == 1 &&
          length(classifier_copy->label_info_list) == 1,
      "copied classifier differs from the source");
  auto* label_copy = static_cast<NvDsLabelInfo*>(classifier_copy->label_info_list->data);
  require(label_copy != label && label_copy->base_meta.batch_meta == copied && label_copy->label_id == 3 &&
          label_copy->result_class_id == 7 && label_copy->result_prob == 0.75f &&
          std::strcmp(label_copy->result_label, "jersey") == 0 && label_copy->pResult_label &&
          label_copy->pResult_label != label->pResult_label && std::strcmp(label_copy->pResult_label, "away jersey") == 0,
      "the classifier label or its string was not copied");

  // Display text is the copy's own.
  require(length(copied_frame->display_meta_list) == 1, "the copy lost display metadata");
  auto* copied_display = static_cast<NvDsDisplayMeta*>(copied_frame->display_meta_list->data);
  require(copied_display->text_params[0].display_text != display->text_params[0].display_text &&
          std::strcmp(copied_display->text_params[0].display_text, "offside") == 0,
      "display text was not copied");

  // User metadata goes through its copy function. An entry without one is
  // not carried to the copy.
  require(payload_copies == 1, "the copy function did not run exactly once");
  require(length(copied_frame->frame_user_meta_list) == 1, "the copy carries an entry that has no copy function");
  auto* copied_user = static_cast<NvDsUserMeta*>(copied_frame->frame_user_meta_list->data);
  require(static_cast<Payload*>(copied_user->user_meta_data)->value == 7, "the copied payload differs");

  // Independent: a change to the copy is not a change to the source, and each
  // outlives the other.
  copied_frame->frame_num = 99;
  require(frame->frame_num == 21, "changing the copy changed the source");
  if (release_source_first) {
    gst_buffer_unref(buffer);
    require(payload_releases == 2, "the source's user metadata was not released once each");
    require(copied_frame->frame_num == 99 && static_cast<Payload*>(copied_user->user_meta_data)->value == 7 &&
            std::strcmp(label_copy->pResult_label, "away jersey") == 0,
        "the copy did not outlive its source");
    gst_buffer_unref(copy);
  } else {
    gst_buffer_unref(copy);
    require(payload_releases == 1 && frame->frame_num == 21 && std::strcmp(label->pResult_label, "away jersey") == 0,
        "the source did not outlive its copy");
    gst_buffer_unref(buffer);
  }
  require(payload_releases == 3, "user metadata was not released exactly once per owner");
}

void remove_parent() {
  NvDsBatchMeta* batch = nullptr;
  GstBuffer* buffer = buffer_with_batch(&batch);
  auto* frame = add_frame(batch, 0, 0);
  auto* parent = nvds_acquire_obj_meta_from_pool(batch);
  auto* child = nvds_acquire_obj_meta_from_pool(batch);
  nvds_add_obj_meta_to_frame(frame, parent, nullptr);
  nvds_add_obj_meta_to_frame(frame, child, parent);
  nvds_remove_obj_meta_from_frame(frame, parent);
  require(frame->num_obj_meta == 1 && length(frame->obj_meta_list) == 1 && frame->obj_meta_list->data == child,
      "removing the parent changed its child");
  // The pool owns the removed record. Never dereference the old parent.
  require(child->parent == parent, "removing the parent rewrote the child's link");
  child->parent = nullptr;
  gst_buffer_unref(buffer);
}

// Removing returns an entry to its pool, and the pools grow on demand.
void pools() {
  NvDsBatchMeta* batch = nullptr;
  GstBuffer* buffer = buffer_with_batch(&batch);
  NvDsFrameMeta* frame = add_frame(batch, 0, 1);
  std::vector<NvDsObjectMeta*> objects;
  for (int i = 0; i < 5000; ++i) {
    NvDsObjectMeta* object = nvds_acquire_obj_meta_from_pool(batch);
    require(object, "the object pool did not grow");
    object->class_id = i;
    nvds_add_obj_meta_to_frame(frame, object, nullptr);
    objects.push_back(object);
  }
  require(frame->num_obj_meta == 5000 && length(frame->obj_meta_list) == 5000, "objects were lost");
  for (int i = 0; i < 5000; i += 2)
    nvds_remove_obj_meta_from_frame(frame, objects[i]);
  require(frame->num_obj_meta == 2500 && length(frame->obj_meta_list) == 2500, "objects were not removed");
  for (NvDsMetaList* item = frame->obj_meta_list; item; item = item->next)
    require(static_cast<NvDsObjectMeta*>(item->data)->class_id % 2 == 1, "the wrong objects were removed");
  // An entry that is acquired and never attached is reclaimed with the batch.
  require(nvds_acquire_obj_meta_from_pool(batch), "no object metadata");
  nvds_remove_frame_meta_from_batch(batch, frame);
  require(batch->num_frames_in_batch == 0 && !batch->frame_meta_list, "the frame was not removed");
  gst_buffer_unref(buffer);
}

// The lock is recursive. Pool operations take it themselves, so threads can
// acquire at once. Adding does not make a parent's list safe on its own: the
// list head is read before the lock and stored after it. A caller that adds
// from several threads holds the lock across the call.
void locking() {
  NvDsBatchMeta* batch = nullptr;
  GstBuffer* buffer = buffer_with_batch(&batch);
  NvDsFrameMeta* frame = add_frame(batch, 0, 1);
  nvds_acquire_meta_lock(batch);
  nvds_acquire_meta_lock(batch);
  nvds_release_meta_lock(batch);
  nvds_release_meta_lock(batch);

  constexpr int kThreads = 4;
  constexpr int kEach = 2000;
  std::vector<std::vector<NvDsObjectMeta*>> acquired(kThreads);
  std::vector<std::thread> threads;
  for (int thread = 0; thread < kThreads; ++thread) {
    threads.emplace_back([&, thread] {
      for (int i = 0; i < kEach; ++i) {
        NvDsObjectMeta* object = nvds_acquire_obj_meta_from_pool(batch);
        acquired[thread].push_back(object);
        nvds_acquire_meta_lock(batch);
        nvds_add_obj_meta_to_frame(frame, object, nullptr);
        nvds_release_meta_lock(batch);
      }
    });
  }
  for (auto& thread : threads)
    thread.join();
  std::set<NvDsObjectMeta*> distinct;
  for (const auto& list : acquired)
    distinct.insert(list.begin(), list.end());
  require(distinct.size() == kThreads * kEach && !distinct.count(nullptr), "two threads acquired one entry");
  require(frame->num_obj_meta == kThreads * kEach && length(frame->obj_meta_list) == kThreads * kEach,
      "entries added under the lock were lost");
  gst_buffer_unref(buffer);
}

// One value per name for the whole process, outside the SDK's own range.
void registry() {
  const NvDsMetaType first = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.FIRST"));
  const NvDsMetaType second = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.SECOND"));
  require(first != second, "two names share a metadata type");
  require(first > NVDS_START_USER_META && second > NVDS_START_USER_META, "a user type is inside the SDK's range");
  require(nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.FIRST")) == first, "a name changed its type");
  std::atomic<bool> same{true};
  std::vector<std::thread> threads;
  for (int thread = 0; thread < 4; ++thread)
    threads.emplace_back([&] {
      for (int i = 0; i < 1000; ++i)
        if (nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.SECOND")) != second)
          same = false;
    });
  for (auto& thread : threads)
    thread.join();
  require(same, "a name changed its type under concurrent lookups");
}

// The stream events the mux sends and the stitcher and the videoprep base parse.
void events() {
  guint source = 0;
  GstEvent* event = gst_nvevent_new_pad_added(7);
  require(GST_EVENT_TYPE(event) == static_cast<GstEventType>(GST_NVEVENT_PAD_ADDED), "wrong pad-added type");
  gst_nvevent_parse_pad_added(event, &source);
  require(source == 7, "pad-added lost its source");
  gst_event_unref(event);

  event = gst_nvevent_new_pad_deleted(8);
  require(GST_EVENT_TYPE(event) == static_cast<GstEventType>(GST_NVEVENT_PAD_DELETED), "wrong pad-deleted type");
  gst_nvevent_parse_pad_deleted(event, &source);
  require(source == 8, "pad-deleted lost its source");
  gst_event_unref(event);

  event = gst_nvevent_new_stream_eos(9);
  require(GST_EVENT_TYPE(event) == static_cast<GstEventType>(GST_NVEVENT_STREAM_EOS), "wrong stream-eos type");
  gst_nvevent_parse_stream_eos(event, &source);
  require(source == 9, "stream-eos lost its source");
  gst_event_unref(event);

  event = gst_nvevent_new_stream_reset(10);
  require(GST_EVENT_TYPE(event) == static_cast<GstEventType>(GST_NVEVENT_STREAM_RESET), "wrong stream-reset type");
  gst_nvevent_parse_stream_reset(event, &source);
  require(source == 10, "stream-reset lost its source");
  gst_event_unref(event);

  gchar* stream = nullptr;
  event = gst_nvevent_new_stream_start(11, const_cast<gchar*>("camera-left"));
  require(GST_EVENT_TYPE(event) == static_cast<GstEventType>(GST_NVEVENT_STREAM_START), "wrong stream-start type");
  gst_nvevent_parse_stream_start(event, &source, &stream);
  require(source == 11 && stream && std::strcmp(stream, "camera-left") == 0, "stream-start lost its fields");
  g_free(stream);
  // They are serialized downstream events, so elements order them with buffers.
  require(GST_EVENT_IS_DOWNSTREAM(event) && GST_EVENT_IS_SERIALIZED(event), "a stream event is not serialized");
  gst_event_unref(event);
}

void queries() {
  GstQuery* query = gst_nvquery_batch_size_new();
  require(gst_nvquery_is_batch_size(query), "not a batch-size query");
  guint batch_size = 0;
  gst_nvquery_batch_size_set(query, 2);
  require(gst_nvquery_batch_size_parse(query, &batch_size) && batch_size == 2, "the batch size was lost");
  gst_query_unref(query);

  query = gst_nvquery_numStreams_size_new();
  require(gst_nvquery_is_numStreams_size(query) && !gst_nvquery_is_batch_size(query), "not a stream-count query");
  guint streams = 0;
  gst_nvquery_numStreams_size_set(query, 3);
  require(gst_nvquery_numStreams_size_parse(query, &streams) && streams == 3, "the stream count was lost");
  gst_query_unref(query);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    attach();
    for (const auto method : {Copy::Buffer, Copy::Metadata, Copy::Writable}) {
      deep_copy(method, true);
      deep_copy(method, false);
    }
    remove_parent();
    pools();
    locking();
    registry();
    events();
    queries();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  std::cout << "Batch metadata tests passed\n";
  return 0;
}
