#pragma once

#include "process.hpp"

#include <plainroot/source/source.h>

#include <string_view>

namespace plainroot::ide {

bool has_source_task(plainroot_source_language_v1 mode);
ProcessResult run_saved_source_task(const std::filesystem::path& root,
                                    const std::filesystem::path& file,
                                    plainroot_source_language_v1 mode,
                                    std::string_view selection, std::stop_token stop = {});

}  // namespace plainroot::ide
