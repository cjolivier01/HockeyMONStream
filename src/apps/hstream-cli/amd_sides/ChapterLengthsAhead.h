#pragma once

#include <glib.h>

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/ChapterLengths.h"

// The lengths of a recording's chapters, asked ahead of the application, for AMD.
//
// The application's playback horizon adds up every chapter of both cameras (PipelineApp.cpp:
// playback_horizon_ns over duration_for_source_ns), and a chapter's length is read from its file once a
// process and remembered (ChapterLengths.h). The first ask is the application's own, on its main loop: the
// progress callback's first call, which holds the two locks the streaming thread's callbacks wait for, or
// a launch's first seek where that comes first. Every chapter is opened there, one after the other, and
// the stream waits meanwhile.
//
// This asks first, on a thread of its own (common/RunAhead.h), beside a launch's first sources: the same
// lengths by the same paths, so that the application's ask finds each remembered and costs a look at its
// file. The application asks as before, and no answer of its changes.
//
// The paths are the application's. A length is remembered under the path it was asked by, so a chapter
// asked by another spelling of its path is read for nothing, and the application reads it again:
// ChapterPathsAsAsked forms each as PipelineApp.cpp does (split_uri_list, file_uri_to_path,
// duration_for_source_ns), and amd_chapter_lengths_ahead_test holds those functions' text. That is not
// how the sources' side names a chapter's file for its reader (Sources.cpp, ChapterFile), which takes an
// entry's plain path where that names a file.
//
// One reading at a time, and none once one has run to its end: what it asked is remembered for the
// process, and a launch has one recording. A reading that was ended before its last chapter leaves the
// rest to the next one, which sources that are made again begin, or to the application.
//
// The thread asks from the last chapter of the last source to the first of the first; the application
// asks from the first. They may ask at once: ChapterLengths holds no lock while a chapter is read, so
// neither waits for the other's chapter there. The reader below it opens one file at a time, though
// (hm::getVideoInfo is OpenCV's, whose opens take turns), and two askers in one order would each open
// every chapter the other opens, one behind the other, twice the application's time before. From the two
// ends they share the chapters between them, and the application's ask takes no longer than it did alone.
//
// A reading belongs to whoever began it, and End() is its owner's: the thread is asked to stop, which it
// does before its next chapter (a read is not interrupted), and is waited for, with no lock held. Begin()
// never waits. Neither is called under a lock that a chapter's read, or whoever waits for End(), needs.
// docs/gpu-backend-one-application-plan.md, unit 24b.
struct NvDsSourceConfig;

namespace hm::application::amd {

// The files the application asks one source's length by, each named as the application names it, in the
// application's order: for an enabled source of recorded files, the entries of its list, split at `;`,
// with the blanks at an entry's two ends dropped and an entry that is empty then left out, or the
// source's `uri` as it stands where the list has no entry; and of each entry that begins `file://`, the
// path g_filename_from_uri gives. They end before the first entry that has no such path: the application's
// sum of the source ends there, and asks no entry behind it. Nothing for any other source.
std::vector<std::string> ChapterPathsAsAsked(const NvDsSourceConfig& source);

// The same for each of a pipeline's `count` sources, in their order: what the playback horizon asks.
std::vector<std::vector<std::string>> ChapterPathsAsAsked(guint count, const NvDsSourceConfig* sources);

class ChapterLengthsAhead {
 public:
  // One chapter's length by its path, as the application asks it.
  using Ask = std::function<ChapterLength(const std::string& path)>;

  explicit ChapterLengthsAhead(Ask ask);
  // Ends a reading that stands, whoever began it: asks it to stop and waits for its thread.
  ~ChapterLengthsAhead();
  ChapterLengthsAhead(const ChapterLengthsAhead&) = delete;
  ChapterLengthsAhead& operator=(const ChapterLengthsAhead&) = delete;

  // Begins a reading for `owner` and returns at once: a thread asks every path of `sources`, from the
  // last source's last to the first source's first, whatever each answers. Nothing is begun while a
  // reading stands, once one has run to its end, or where no source has a path. Where no thread can be
  // started nothing is read, and the reading stands until it is ended.
  void Begin(const void* owner, std::vector<std::vector<std::string>> sources);

  // Ends the reading `owner` began: its thread asks no further chapter, and is waited for. Where the
  // thread is in a read, that is one read's time. Nothing for another owner's reading, or where none
  // stands.
  void End(const void* owner);

  // Whether a reading stands: one was begun and has not been ended. Its thread may have finished.
  bool Reading() const;

  // Whether a reading has run to its end: every path of every source asked. Nothing is begun from then
  // on.
  bool Done() const;

  // The process's own, over hm::application::RecordedChapterLength. It goes with the process: an exit
  // that finds a reading standing asks it to stop and waits for its thread.
  static ChapterLengthsAhead& OfTheProcess();

 private:
  void Read(const std::vector<std::vector<std::string>>& sources, const std::atomic<bool>& stop);

  const Ask ask_;
  std::atomic<bool> done_{false};
  // Guards the three below. Not held while a chapter is read or a thread is waited for.
  mutable std::mutex mutex_;
  // Whose reading stands, the word that stops its thread, and the thread's own future, which waits for
  // the thread where it goes.
  const void* owner_ = nullptr;
  std::shared_ptr<std::atomic<bool>> stop_;
  std::future<void> reading_;
};

} // namespace hm::application::amd
