#pragma once

#include "debug_session.hpp"
#include "project.hpp"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace plainroot::ide {

class DebugWorker {
 public:
  using Publish = std::function<void(uint64_t, DebugSnapshot)>;
  explicit DebugWorker(Publish publish);
  ~DebugWorker();
  bool start(uint64_t generation, BuildProfile profile, DebugLocation breakpoint);
  void advance(DebugAction action);
  void terminate();
  void stop();

 private:
  struct Launch {
    uint64_t generation;
    BuildProfile profile;
    DebugLocation breakpoint;
  };

  void run(std::stop_token stop);
  DebugSnapshot debug(const Launch& launch, std::stop_token stop);
  Publish publish_;
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::optional<Launch> pending_;
  std::optional<DebugAction> action_;
  std::stop_source cancel_;
  bool active_ = false;
  std::jthread worker_;
};

}  // namespace plainroot::ide
