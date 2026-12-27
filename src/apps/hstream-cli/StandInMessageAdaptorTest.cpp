// A stand-in for a protocol adaptor of the SDK's message broker library: the shared object that
// libnvds_msgbroker.so loads where a configuration names libnvds_kafka_proto.so or one like it.
// It reaches no broker. Each call writes one line to the file HSTREAM_TEST_ADAPTOR_LOG names, so
// that deepstream_sample_features_test can read what the application's cloud-to-device messages
// asked of a broker. A connection string that holds "absent" is a broker that is not there.
//
// The eight functions are the ones the library looks up by name, with the SDK's signatures
// (nvds_msgapi.h), written here with plain types: the adaptor is found by its symbols.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

std::mutex mutex;

void Log(const std::string& line) {
  const char* path = std::getenv("HSTREAM_TEST_ADAPTOR_LOG");
  if (!path) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex);
  if (FILE* file = std::fopen(path, "a")) {
    std::fprintf(file, "%s\n", line.c_str());
    std::fclose(file);
  }
}

struct Connection {
  std::string broker;
};

} // namespace

extern "C" {

typedef void (*ConnectCallback)(void* handle, int event);
typedef void (*SendCallback)(void* user, int status);
typedef void (*SubscribeCallback)(int status, void* message, int length, char* topic, void* user);

void* nvds_msgapi_connect(char* connection, ConnectCallback, char* configuration) {
  const std::string broker = connection ? connection : "";
  Log("connect " + broker + " configuration=" + (configuration ? configuration : "none"));
  if (broker.find("absent") != std::string::npos) {
    return nullptr;
  }
  return new Connection{broker};
}

int nvds_msgapi_send(void*, char*, const uint8_t*, size_t) {
  return 0;
}

int nvds_msgapi_send_async(void*, char*, const uint8_t*, size_t, SendCallback, void*) {
  return 0;
}

int nvds_msgapi_subscribe(void* handle, char** topics, int count, SubscribeCallback, void*) {
  // The library hands the topics over in an order of its own: written down sorted.
  std::vector<std::string> names(topics, topics + count);
  std::sort(names.begin(), names.end());
  std::string line = "subscribe " + static_cast<Connection*>(handle)->broker + ":";
  for (const std::string& name : names) {
    line += " " + name;
  }
  Log(line);
  return 0;
}

void nvds_msgapi_do_work(void*) {}

int nvds_msgapi_disconnect(void* handle) {
  Connection* connection = static_cast<Connection*>(handle);
  Log("disconnect " + connection->broker);
  delete connection;
  return 0;
}

char* nvds_msgapi_getversion(void) {
  static char version[] = "2.0";
  return version;
}

char* nvds_msgapi_get_protocol_name(void) {
  static char name[] = "HSTREAM_TEST";
  return name;
}

// No signature: the library then gives every connection a handle of its own.
int nvds_msgapi_connection_signature(char*, char*, char* output, int length) {
  if (output && length > 0) {
    output[0] = '\0';
  }
  return 0;
}

} // extern "C"
