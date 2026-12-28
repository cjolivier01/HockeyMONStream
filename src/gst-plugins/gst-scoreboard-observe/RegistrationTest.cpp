#include <dlfcn.h>
#include <gst/gst.h>

#include <atomic>
#include <iostream>
#include <thread>

extern "C" bool register_test_observer();
extern "C" bool attach_test_board();

namespace {
using Operation = bool (*)();

bool BothCopies(Operation application, Operation plugin) {
  if (!plugin || application == plugin)
    return false;
  std::atomic<int> ready{0};
  auto run = [&](Operation operation) {
    ++ready;
    while (ready.load() != 2)
      std::this_thread::yield();
    return operation();
  };
  bool loaded = false;
  std::thread other([&] { loaded = run(plugin); });
  const bool local = run(application);
  other.join();
  return local && loaded;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 2)
    return 1;
  auto* plugin = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!plugin) {
    std::cerr << dlerror() << '\n';
    return 1;
  }
  auto symbol = [&](const char* name) { return reinterpret_cast<Operation>(dlsym(plugin, name)); };
  if (!BothCopies(register_test_observer, symbol("register_test_observer")) ||
      !BothCopies(attach_test_board, symbol("attach_test_board"))) {
    std::cerr << "Independently linked scoreboard observers could not share the GStreamer registry\n";
    return 1;
  }
}
