// The Pipeline tab's wire: sessions, the graph, an element's properties, and a property set.
#include <gst/gst.h>
#include <json-glib/json-glib.h>

#include <iostream>
#include <stdexcept>
#include <vector>

#include "hstream/src/libs/program/PipelineInspector.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// An element with a secret property and a long one.
struct Probe {
  GstElement parent;
  gchar* password;
  gchar* notes;
  gint token_count;
  gint page_count;
  gint sheet_count;
};
struct ProbeClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(Probe, probe, GST_TYPE_ELEMENT)
void probe_set(GObject* object, guint id, const GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<Probe*>(object);
  if (id == 3 || id == 4 || id == 5) {
    (id == 3 ? self->token_count : id == 4 ? self->page_count : self->sheet_count) = g_value_get_int(value);
    return;
  }
  gchar** field = id == 1 ? &self->password : &self->notes;
  g_free(*field);
  *field = g_value_dup_string(value);
}
void probe_get(GObject* object, guint id, GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<Probe*>(object);
  if (id == 3 || id == 4 || id == 5) {
    g_value_set_int(value, id == 3 ? self->token_count : id == 4 ? self->page_count : self->sheet_count);
    return;
  }
  g_value_set_string(value, id == 1 ? self->password : self->notes);
}
void probe_class_init(ProbeClass* type) {
  auto* object = G_OBJECT_CLASS(type);
  object->set_property = probe_set;
  object->get_property = probe_get;
  const auto live = static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING);
  g_object_class_install_property(object, 1, g_param_spec_string("password", "", "", "", live));
  g_object_class_install_property(object, 2, g_param_spec_string("notes", "", "", "", live));
  // A number whose name is a secret's. Text alone is redacted whatever it is called, so only a property
  // of another type can tell the name rule from that one; its value differs from its default, so a leak
  // of either field would show.
  g_object_class_install_property(object, 3, g_param_spec_int("token-count", "", "", 0, 99, 7, live));
  g_object_class_install_property(object, 4, g_param_spec_int("page-count", "", "", 0, 99, 1, live));
  // A second plain number, so that a list a run fences can be seen to admit one and refuse the other.
  g_object_class_install_property(object, 5, g_param_spec_int("sheet-count", "", "", 0, 99, 2, live));
}
void probe_init(Probe* self) {
  self->token_count = 42;
  self->page_count = 1;
  self->sheet_count = 2;
}

// One record, parsed.
struct Reply {
  JsonParser* parser = json_parser_new();
  JsonObject* object = nullptr;
  explicit Reply(const std::string& line) {
    const std::string prefix = "HSTREAM_PIPELINE_INSPECTOR ";
    Check(line.rfind(prefix, 0) == 0, "a record without its prefix: " + line.substr(0, 60));
    Check(!line.empty() && line.back() == '\n' && line.find('\n') == line.size() - 1, "a record is not one line");
    GError* error = nullptr;
    Check(
        json_parser_load_from_data(parser, line.c_str() + prefix.size(), -1, &error),
        std::string("a record that is not JSON: ") + (error ? error->message : ""));
    JsonNode* root = json_parser_get_root(parser);
    Check(root && JSON_NODE_HOLDS_OBJECT(root), "a record that is not an object");
    object = json_node_get_object(root);
    Check(Number("version") == 1, "a record without version 1");
  }
  ~Reply() {
    g_object_unref(parser);
  }
  bool Has(const char* name) const {
    return json_object_has_member(object, name);
  }
  std::string Text(const char* name) const {
    Check(Has(name), std::string("no member ") + name);
    return json_object_get_string_member(object, name);
  }
  gint64 Number(const char* name) const {
    Check(Has(name), std::string("no member ") + name);
    return json_object_get_int_member(object, name);
  }
  JsonArray* List(const char* name) const {
    Check(Has(name), std::string("no member ") + name);
    return json_object_get_array_member(object, name);
  }
  bool Ok(const char* kind, gint64 request) const {
    return Text("kind") == kind && Number("requestId") == request && Text("status") == "ok";
  }
  bool Failed(const char* kind, gint64 request) const {
    return Text("kind") == kind && Number("requestId") == request && Text("status") == "error" && Has("message");
  }
};

std::string Encoded(const std::string& text) {
  gchar* encoded = g_base64_encode(reinterpret_cast<const guchar*>(text.data()), text.size());
  std::string token = encoded;
  g_free(encoded);
  return token;
}

// The member of a list of objects whose `name` is given.
JsonObject* Named(JsonArray* list, const char* member, const std::string& name) {
  for (guint index = 0; index < json_array_get_length(list); ++index) {
    JsonObject* entry = json_array_get_object_element(list, index);
    if (name == json_object_get_string_member(entry, member))
      return entry;
  }
  return nullptr;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    GError* error = nullptr;
    GstElement* graph = gst_parse_launch("videotestsrc name=source ! queue name=hold ! fakesink name=end", &error);
    Check(graph && !error, "the test's graph");
    auto* probe_element = GST_ELEMENT(g_object_new(probe_get_type(), "name", "probe", nullptr));
    gst_bin_add(GST_BIN(graph), probe_element);
    // A name holding the separator the path joins its parts with. The path carries each part's length,
    // so this name is still one part, and the run's list must be asked with the whole of it.
    auto* odd_element = GST_ELEMENT(g_object_new(probe_get_type(), "name", "odd/name", nullptr));
    gst_bin_add(GST_BIN(graph), odd_element);
    const std::string notes = "kept out of the record";
    g_object_set(probe_element, "password", "hunter2", "notes", notes.c_str(), nullptr);
    Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the graph does not play");
    Check(gst_element_get_state(graph, nullptr, nullptr, 5 * GST_SECOND) != GST_STATE_CHANGE_FAILURE, "no state");

    hm::program::PipelineInspector inspector(graph, 0);
    // Before a session is open every request is stale.
    {
      const Reply early(inspector.Answer("inspect-pipeline 1 0 1"));
      Check(
          early.Failed("graph", 1) && early.Text("message").rfind("Stale pipeline inspector", 0) == 0,
          "a request before the first session was answered");
    }
    // A session names the stage and a generation that counts from one.
    {
      const Reply session(inspector.Session());
      Check(
          session.Ok("session", 0) && session.Number("stage") == 0 && session.Number("generation") == 1,
          "the first session");
      Check(!session.Has("toneControlsVersion"), "the session offers the typed tone transaction");
    }

    // The graph: every element with its path, and the links between their pads.
    std::string hold_path, probe_path, odd_path;
    {
      const Reply reply(inspector.Answer("inspect-pipeline 7 0 1"));
      Check(reply.Ok("graph", 7) && reply.Number("stage") == 0 && reply.Number("generation") == 1, "the graph");
      JsonArray* nodes = reply.List("nodes");
      for (const char* name : {"source", "hold", "end", "probe", "odd/name"}) {
        JsonObject* node = Named(nodes, "name", name);
        Check(node != nullptr, std::string("the graph has no node ") + name);
        const std::string path = json_object_get_string_member(node, "path");
        Check(
            std::string(json_object_get_string_member(node, "id")) == "0:" + path &&
                json_object_get_int_member(node, "appIndex") == 0 && !json_object_get_boolean_member(node, "bin"),
            std::string("the node ") + name);
        if (std::string(name) == "hold") {
          hold_path = path;
          Check(std::string(json_object_get_string_member(node, "factory")) == "queue", "the queue's factory");
          Check(std::string(json_object_get_string_member(node, "state")) == "PLAYING", "the queue's state");
        }
        if (std::string(name) == "probe")
          probe_path = path;
        if (std::string(name) == "odd/name")
          odd_path = path;
      }
      // The pipeline itself is the one bin, and the others name it as their parent.
      JsonObject* hold = Named(nodes, "name", "hold");
      const std::string parent = json_object_get_string_member(hold, "parentId");
      JsonObject* top = Named(nodes, "id", parent);
      Check(
          top && json_object_get_boolean_member(top, "bin") &&
              std::string(json_object_get_string_member(top, "parentId")).empty(),
          "the parent of an element is not the pipeline");
      JsonArray* edges = reply.List("edges");
      Check(json_array_get_length(edges) == 2, "the graph's links");
      JsonObject* into = Named(edges, "sink", "0:" + hold_path);
      JsonObject* out = Named(edges, "source", "0:" + hold_path);
      Check(
          into && out && std::string(json_object_get_string_member(into, "sinkPad")) == "sink" &&
              std::string(json_object_get_string_member(into, "sourcePad")) == "src" &&
              std::string(json_object_get_string_member(out, "sourcePad")) == "src",
          "the queue's links");
    }

    const auto properties = [&](const std::string& path, gint64 request) {
      return inspector.Answer("inspect-properties " + std::to_string(request) + " 0 1 0 " + Encoded(path));
    };
    // An element's properties, with what the tab needs to edit one.
    {
      const Reply reply(properties(hold_path, 8));
      Check(
          reply.Ok("properties", 8) && reply.Text("path") == hold_path && reply.Text("nodeId") == "0:" + hold_path &&
              reply.Number("appIndex") == 0 && reply.Number("generation") == 1,
          "the queue's properties");
      JsonObject* buffers = Named(reply.List("properties"), "name", "max-size-buffers");
      Check(buffers != nullptr, "the queue has no max-size-buffers");
      Check(
          std::string(json_object_get_string_member(buffers, "kind")) == "integer" &&
              std::string(json_object_get_string_member(buffers, "applyMode")) == "playing" &&
              std::string(json_object_get_string_member(buffers, "value")) == "200" &&
              json_object_get_boolean_member(buffers, "editable") &&
              std::string(json_object_get_string_member(buffers, "editReason")) == "Live edit",
          "a number that changes while playing is not offered for editing");
      // The element's name is text, which the tab has no live editor for.
      JsonObject* name = Named(reply.List("properties"), "name", "name");
      Check(
          name && !json_object_get_boolean_member(name, "editable") &&
              std::string(json_object_get_string_member(name, "kind")) == "text",
          "a text property is offered for editing");
      // A choice lists its values.
      JsonObject* leaky = Named(reply.List("properties"), "name", "leaky");
      Check(
          leaky && std::string(json_object_get_string_member(leaky, "kind")) == "enum" &&
              json_array_get_length(json_object_get_array_member(leaky, "choices")) == 3,
          "a choice without its values");
    }
    // What the run refuses by name is neither offered nor set, though its type and flags would allow
    // it. An inspector given no list admits whatever its own rules do, which the cases above use.
    // The list is asked with the name a command addresses the element by, which the path carries as its
    // last part, after that part's length and a colon.
    {
      std::vector<std::pair<std::string, std::string>> asked;
      hm::program::PipelineInspector fenced(graph, 0, [&](std::string_view element, std::string_view property) {
        asked.emplace_back(element, property);
        return element == "probe" && property != "page-count";
      });
      const Reply opened(fenced.Session());
      const auto generation = std::to_string(json_object_get_int_member(opened.object, "generation"));
      const Reply listed(fenced.Answer("inspect-properties 11 0 " + generation + " 0 " + Encoded(probe_path)));
      Check(!asked.empty(), "the run's list was not asked");
      for (const auto& [element, property] : asked)
        Check(element == "probe", "the list was asked for " + element + ", not probe");
      JsonObject* refused = Named(listed.List("properties"), "name", "page-count");
      JsonObject* offered = Named(listed.List("properties"), "name", "sheet-count");
      Check(
          refused && !json_object_get_boolean_member(refused, "editable") &&
              std::string(json_object_get_string_member(refused, "editReason")) ==
                  "This run does not change this property",
          "a property the run refuses was offered");
      Check(offered && json_object_get_boolean_member(offered, "editable"), "a property the run admits was refused");
      const Reply set(fenced.Answer(
          "inspect-set-property 12 0 " + generation + " 0 " + Encoded(probe_path) + " " + Encoded("page-count") + " " +
          Encoded("3")));
      Check(
          set.Text("status") == "error" && set.Text("message") == "This run does not change this property",
          "a property the run refuses was set");
      const Reply allowed(fenced.Answer(
          "inspect-set-property 13 0 " + generation + " 0 " + Encoded(probe_path) + " " + Encoded("sheet-count") + " " +
          Encoded("3")));
      Check(allowed.Text("status") == "ok", "a property the run admits was not set");
      Check(
          reinterpret_cast<Probe*>(probe_element)->sheet_count == 3,
          "the set the run admits did not reach the element");
      // The element whose own name holds the separator: the list is asked with the whole name, so a
      // run that admits only `probe` refuses it rather than reading it as the part after the slash.
      asked.clear();
      const Reply other(fenced.Answer("inspect-properties 14 0 " + generation + " 0 " + Encoded(odd_path)));
      Check(!asked.empty(), "the run's list was not asked for the element whose name holds a separator");
      for (const auto& [element, property] : asked)
        Check(element == "odd/name", "the list was asked for " + element + ", not odd/name");
      JsonObject* elsewhere = Named(other.List("properties"), "name", "sheet-count");
      Check(
          elsewhere && !json_object_get_boolean_member(elsewhere, "editable"),
          "an element the run does not name was offered");
      // A path whose length is no number this machine can hold names no element, so the run's list is
      // not asked at all and nothing of it is offered.
      asked.clear();
      const Reply unreadable(
          fenced.Answer("inspect-properties 15 0 " + generation + " 0 " + Encoded("99999999999999999999:x")));
      Check(asked.empty(), "the run's list was asked for a path that names no element");
      Check(unreadable.Text("status") == "error", "a path whose length overflows was read");
    }

    // A secret property's value is never sent: one the service knows by its name, and any text.
    {
      const Reply reply(properties(probe_path, 9));
      for (const char* name : {"password", "notes", "token-count"}) {
        JsonObject* secret = Named(reply.List("properties"), "name", name);
        Check(
            secret && std::string(json_object_get_string_member(secret, "value")) == "[redacted]" &&
                json_object_get_boolean_member(secret, "secret") &&
                !json_object_get_boolean_member(secret, "editable") &&
                std::string(json_object_get_string_member(secret, "editReason")) == "Sensitive value is read-only",
            std::string("a secret property: ") + name);
      }
      Check(properties(probe_path, 9).find("hunter2") == std::string::npos, "a password is in a record");
      Check(properties(probe_path, 9).find("kept out") == std::string::npos, "a text value is in a record");
    }

    const auto set = [&](const std::string& path,
                         const std::string& property,
                         const std::string& value,
                         gint64 request,
                         const char* generation = "1",
                         const char* instance = "0") {
      return inspector.Answer(
          "inspect-set-property " + std::to_string(request) + " 0 " + generation + " " + instance + " " +
          Encoded(path) + " " + Encoded(property) + " " + Encoded(value));
    };
    // A property set, and what the element then holds.
    {
      const Reply reply(set(hold_path, "max-size-buffers", "7", 10));
      Check(
          reply.Ok("set-result", 10) && reply.Text("property") == "max-size-buffers" &&
              reply.Text("nodeId") == "0:" + hold_path,
          "a property set");
      GstElement* hold = gst_bin_get_by_name(GST_BIN(graph), "hold");
      guint buffers = 0;
      g_object_get(hold, "max-size-buffers", &buffers, nullptr);
      gst_object_unref(hold);
      Check(buffers == 7, "the element did not take the value");
    }
    // What the tab may not set: a text property, a secret one, a property the element does not have, and a
    // value the property cannot take. The element keeps what it had.
    struct Refused {
      std::string path;
      const char* property;
      const char* value;
    };
    const std::vector<Refused> refused = {
        {hold_path, "name", "other"},
        {probe_path, "password", "x"},
        {hold_path, "speed", "1"},
        {hold_path, "max-size-buffers", "many"}};
    for (const auto& [path, property, value] : refused) {
      const Reply reply(set(path, property, value, 11));
      Check(reply.Failed("set-result", 11), std::string("a set that should be refused: ") + property);
    }
    {
      gchar* password = nullptr;
      g_object_get(probe_element, "password", &password, nullptr);
      const std::string kept = password ? password : "";
      g_free(password);
      Check(kept == "hunter2", "a secret property was set");
    }
    // An element that is not there, and a pipeline instance the run does not have.
    Check(
        Reply(set("7:missing", "max-size-buffers", "1", 12)).Failed("set-result", 12), "an element that is not there");
    Check(Reply(properties("7:missing", 13)).Failed("properties", 13), "the properties of no element");
    Check(Reply(set(hold_path, "max-size-buffers", "1", 14, "1", "1")).Failed("set-result", 14), "another instance");

    // A request of another generation or stage is stale, and says so in the words the desktop reads.
    for (const auto* stale : {"inspect-pipeline 15 0 2", "inspect-pipeline 15 1 1"}) {
      const Reply reply(inspector.Answer(stale));
      Check(
          reply.Failed("graph", 15) && reply.Text("message").rfind("Stale pipeline inspector", 0) == 0 &&
              reply.Has("stage") && reply.Has("generation"),
          std::string("not stale: ") + stale);
    }
    Check(Reply(set(hold_path, "max-size-buffers", "9", 16, "2")).Failed("set-result", 16), "a stale set");
    {
      GstElement* hold = gst_bin_get_by_name(GST_BIN(graph), "hold");
      guint buffers = 0;
      g_object_get(hold, "max-size-buffers", &buffers, nullptr);
      gst_object_unref(hold);
      Check(buffers == 7, "a stale set changed the element");
    }
    // The next session has the next generation, and the last one's requests are stale.
    {
      const Reply session(inspector.Session());
      Check(session.Ok("session", 0) && session.Number("generation") == 2 && inspector.generation() == 2, "session 2");
      Check(Reply(inspector.Answer("inspect-pipeline 17 0 1")).Failed("graph", 17), "the last session's request");
      Check(Reply(inspector.Answer("inspect-pipeline 18 0 2")).Ok("graph", 18), "the new session's request");
    }

    // Lines that are no request: the answer is of kind `command`, with request 0.
    const std::string path = Encoded(hold_path), buffers = Encoded("max-size-buffers");
    const std::string bare = "YQ"; // Decodes to nothing: a token must hold at least one byte.
    // Decodes to "a", which an encoder writes "YQ==": a token must be what an encoder would write.
    const std::string loose = "YR==";
    std::string bad_utf8 = Encoded("\xFF\xFE");
    std::string with_nul = Encoded(std::string("a\0b", 3));
    const std::string too_long = Encoded(std::string(16385, 'a'));
    const std::vector<std::string> malformed = {
        "inspect-pipeline",
        "inspect-pipeline 1 0",
        "inspect-pipeline 1 0 2 3",
        "inspect-pipeline 0 0 2",
        "inspect-pipeline 9223372036854775808 0 2",
        "inspect-pipeline -1 0 2",
        "inspect-pipeline 1 x 2",
        "inspect-pipeline 1 0 0",
        "inspect-pipeline 1 0 2x",
        "inspect-graph 1 0 2",
        "inspect-properties 1 0 2 0",
        "inspect-properties 1 0 2 0 " + path + " extra",
        "inspect-properties 1 0 2 x " + path,
        "inspect-properties 1 0 2 0 " + bare,
        "inspect-properties 1 0 2 0 " + loose,
        "inspect-properties 1 0 2 0 " + bad_utf8,
        "inspect-properties 1 0 2 0 " + with_nul,
        "inspect-properties 1 0 2 0 " + too_long,
        "inspect-properties 1 0 2 0 !!!!",
        "inspect-set-property 1 0 2 0 " + path + " " + buffers,
        "inspect-set-property 1 0 2 0 " + path + " " + buffers + " " + bare,
        "inspect-set-property 1 0 2 0 " + loose + " " + buffers + " " + Encoded("1"),
    };
    for (const auto& line : malformed) {
      const Reply reply(inspector.Answer(line));
      Check(reply.Failed("command", 0), "taken for a request: " + line.substr(0, 70));
    }
    // The largest request number, and a path of the largest size, are requests.
    Check(Reply(inspector.Answer("inspect-pipeline 9223372036854775807 0 2")).Text("status") == "ok", "request 2^63-1");
    Check(
        Reply(inspector.Answer("inspect-properties 19 0 2 0 " + Encoded(std::string(16384, 'a'))))
            .Failed("properties", 19),
        "a path of the largest size was not looked up");
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_object_unref(graph);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
