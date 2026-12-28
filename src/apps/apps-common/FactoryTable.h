#pragma once

// The factory table: which GStreamer element factory the backend the application is built for has
// for six things: five that the files both backends compile ask for by what they do, and the field
// mask's element, which the builder of the mask's bin asks. Those files ask through these functions
// and name no factory of a backend's own.
//
// A program links one definition of the functions it reaches. NVIDIA's is
// DeepStreamFactoryTable.cpp, which //src/apps/apps-common:deepstream_apps_common brings with it.
// There is no default: a program that reaches a caller and links no definition of the entry it
// asks does not link, and the linker names the entry. Three tests link a caller without a
// backend's side and define that entry themselves; each says there that it is the test's own.
//
// Each answer is a factory's name. It is the same every time it is asked and lives as long as the
// program, so a caller may keep the pointer. An entry is asked while a launch is configured, while
// a graph is built or made again, and by the commands that give a render sink a window or capture
// its picture: never for a frame.
// docs/gpu-backend-one-application-plan.md, unit 15.
namespace hm::factories {

// The demux of a batch whose frames are still the sources' own, which is the batch of a launch
// without the stitcher. The application asks it for one source pad a source, `src_NN`. A stitched
// Program's batch is demuxed by hstreambatchdemux on either backend, and the application asks for
// that one by name.
const char* SourceBatchDemux();

// The element of the field mask's bin: it takes the detector's objects and drops the ones outside
// the rink mask. The bin's builder asks, and the builder is its backend's own
// (deepstream_dsfieldmask.h): no file both backends compile asks this one.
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
