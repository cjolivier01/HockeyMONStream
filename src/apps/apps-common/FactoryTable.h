#pragma once

// The factory table: which GStreamer element factory the backend the application is built for has
// for six things that the files both backends compile ask for by what they do. Those files ask
// through these functions and name no factory of a backend's own.
//
// A program links one definition of the functions it reaches. NVIDIA's is
// DeepStreamFactoryTable.cpp, which //src/apps/apps-common:deepstream_apps_common brings with it.
// A program that links a caller without a backend's side, as three tests do, defines what that
// caller asks itself.
//
// Each answer is a factory's name. It is the same every time it is asked and lives as long as the
// program, so a caller may keep the pointer. It is asked while a launch is configured or its graph
// is built, never for a frame.
// docs/gpu-backend-one-application-plan.md, unit 15.
namespace hm::factories {

// The demux of a batch whose frames are still the sources' own, which is the batch of a launch
// without the stitcher. The application asks it for one source pad a source, `src_NN`. A stitched
// Program's batch is demuxed by hstreambatchdemux on either backend, and the application asks for
// that one by name.
const char* SourceBatchDemux();

// The element of the field mask's bin: it takes the detector's objects and drops the ones outside
// the rink mask.
const char* FieldMask();

// The H.264 encoder whose limits on the selected device decide whether an archive is H.264. The
// configurator makes one, hands it to hm::query_encoder_dimensions and lets it go.
const char* H264ArchiveEncoder();

// The video sink that makes its own window. It has the overlay interface, and the application
// still gives a sink of this factory no window handle and does not wait for it to take one.
const char* SinkWithItsOwnWindow();

// The converter of a launch whose configuration names none: one of the two names
// program/VideoConverter.h has.
const char* DefaultVideoConverter();

// The element that analyses the tracked players, between the tracker and the play tracker.
const char* PlayerAnalytics();

} // namespace hm::factories
