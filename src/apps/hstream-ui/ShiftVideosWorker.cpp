#include "src/apps/hstream-ui/ShiftVideosWorker.h"

#include <QtCore/QThread>

#include <utility>

namespace hm::ui {

struct ShiftVideosWorker::Job {
  uint64_t generation = 0;
  shift_videos::Choice choice;
  std::atomic<bool> cancelled{false};
};

ShiftVideosWorker::ShiftVideosWorker(std::filesystem::path game, ShiftVideosReader reader, Delivered delivered)
    : game_(std::move(game)), reader_(std::move(reader)), delivered_(std::move(delivered)) {}

ShiftVideosWorker::~ShiftVideosWorker() {
  cancel();
  if (thread_) {
    // The thread calls back into this object only to post a delivery, which waits for nothing here.
    thread_->wait();
    delete thread_;
  }
}

uint64_t ShiftVideosWorker::request(const shift_videos::Choice& choice) {
  ++generation_;
  pending_ = choice;
  if (job_)
    job_->cancelled = true; // the read in hand is of a selection the person has left
  else
    start();
  return generation_;
}

void ShiftVideosWorker::cancel() {
  ++generation_;
  pending_.reset();
  if (job_)
    job_->cancelled = true;
}

void ShiftVideosWorker::start() {
  auto job = std::make_shared<Job>();
  job->generation = generation_;
  job->choice = *pending_;
  pending_.reset();
  job_ = job;
  thread_ = QThread::create([this, job] {
    const shift_videos::Deliver deliver = [this, job](std::shared_ptr<const shift_videos::Snapshot> snapshot) {
      // Posted to the interface thread, which looks at the generation when the delivery arrives there: a
      // request made in between has raised it.
      QMetaObject::invokeMethod(
          this,
          [this, job, snapshot] {
            if (job->generation == generation_)
              delivered_(snapshot);
          },
          Qt::QueuedConnection);
    };
    reader_(game_, job->choice, deliver, [job] { return job->cancelled.load(); });
  });
  connect(thread_, &QThread::finished, this, [this] {
    // Whatever the read delivered was posted before its thread ended, and has arrived before this.
    thread_->deleteLater();
    thread_ = nullptr;
    job_.reset();
    if (pending_)
      start();
    else if (idle_)
      idle_();
  });
  thread_->start();
}

} // namespace hm::ui
