// A shared object with nothing in it. The loaded-library test copies it under
// the names the runtime selection looks for and maps the copies.
extern "C" int hstream_amd_runtime_fixture() {
  return 0;
}
