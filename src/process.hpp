#pragma once

#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::ide {

struct ProcessResult {
  int exit_code = -1;
  int spawn_error = 0;
  bool canceled = false;
  bool truncated = false;
  std::string output;
  bool ok() const { return exit_code == 0 && !canceled && !spawn_error; }
};

ProcessResult run_process(const std::filesystem::path& directory,
                          const std::vector<std::string>& arguments,
                          std::stop_token stop = {},
                          std::optional<std::string_view> input = {});

}  // namespace plainroot::ide
