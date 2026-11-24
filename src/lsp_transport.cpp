#include "lsp_transport.hpp"

#include <array>
#include <charconv>
#include <cstdlib>
#include <string_view>
#include <strings.h>

namespace plainroot::ide {
namespace {

constexpr size_t max_header = 8192;
constexpr size_t max_body = 2 * 1024 * 1024;

bool parse_length(std::string_view headers, size_t& size) {
  bool found = false;
  while (!headers.empty()) {
    const auto delimiter = headers.find("\r\n");
    const auto row = headers.substr(0, delimiter);
    const auto colon = row.find(':');
    if (colon == row.npos || colon == 0) return false;
    constexpr std::string_view length_name = "Content-Length";
    if (colon == length_name.size() &&
        strncasecmp(row.data(), length_name.data(), length_name.size()) == 0) {
      auto digits = row.substr(colon + 1);
      const auto first = digits.find_first_not_of(" \t");
      if (found || first == digits.npos) return false;
      digits.remove_prefix(first);
      digits = digits.substr(0, digits.find_last_not_of(" \t") + 1);
      const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), size);
      if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() ||
          !size || size > max_body)
        return false;
      found = true;
    }
    if (delimiter == headers.npos) break;
    headers.remove_prefix(delimiter + 2);
  }
  return found;
}

}  // namespace

LspStatus LspTransport::start(const std::filesystem::path& directory,
                              const std::vector<std::string>& arguments) {
  input_.clear();
  return process_.start(directory, arguments);
}

LspStatus LspTransport::send(const json_t* message, LspClock::time_point deadline,
                              std::stop_token stop) {
  if (!running()) return LspStatus::closed;
  if (!message) return LspStatus::rejected;
  std::unique_ptr<char, decltype(&std::free)> payload(json_dumps(message, JSON_COMPACT), std::free);
  if (!payload) return LspStatus::rejected;
  const std::string_view body(payload.get());
  if (body.size() > max_body) return LspStatus::rejected;
  const auto headers = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  const auto sent = process_.write(headers, deadline, stop);
  return sent == LspStatus::ok ? process_.write(body, deadline, stop) : sent;
}

LspStatus LspTransport::receive(LspJson& message, LspClock::time_point deadline,
                                 std::stop_token stop) {
  if (!running()) return LspStatus::closed;
  while (!stop.stop_requested()) {
    const auto delimiter = input_.find("\r\n\r\n");
    if (delimiter == input_.npos) {
      if (input_.size() > max_header) return LspStatus::protocol_error;
    } else {
      size_t size = 0;
      if (delimiter > max_header || !parse_length(std::string_view(input_).substr(0, delimiter), size))
        return LspStatus::protocol_error;
      const auto start = delimiter + 4;
      if (input_.size() - start >= size) {
        message.reset(json_loadb(input_.data() + start, size, JSON_REJECT_DUPLICATES, nullptr));
        input_.erase(0, start + size);
        return json_is_object(message.get()) ? LspStatus::ok : LspStatus::protocol_error;
      }
    }
    std::array<char, 8192> chunk;
    size_t count = 0;
    const auto status = process_.read(chunk, count, deadline, stop);
    if (status != LspStatus::ok) return status;
    input_.append(chunk.data(), count);
  }
  return LspStatus::canceled;
}

void LspTransport::close() noexcept {
  process_.close();
  input_.clear();
}

}  // namespace plainroot::ide
