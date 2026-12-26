// A shared object that defines nothing of an inference runtime. backend_identity_test puts it where the
// loader finds it under the runtime's name, to reach the refusal of a library that lacks the runtime's function.
extern "C" int hstream_backend_identity_test_no_runtime() {
  return 0;
}
