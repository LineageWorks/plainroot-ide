#include "clangd_client.hpp"

#include <plainroot/source/source.h>

#include <glib.h>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
constexpr auto request_timeout = 4s;
constexpr auto write_timeout = 1s;
constexpr size_t result_limit = 128;
constexpr size_t message_limit = 2048;

const char* str(const json_t* object, const char* key) {
  return json_string_value(json_object_get(object, key));
}

std::optional<LspPosition> parse_position(const json_t* object) {
  auto* line = json_object_get(object, "line");
  auto* character = json_object_get(object, "character");
  if (!json_is_integer(line) || !json_is_integer(character) ||
      json_integer_value(line) < 0 || json_integer_value(character) < 0)
    return std::nullopt;
  return LspPosition{static_cast<size_t>(json_integer_value(line)),
                     static_cast<size_t>(json_integer_value(character))};
}

bool under(const fs::path& root, const fs::path& path) {
  const auto relative = path.lexically_relative(root);
  return !relative.empty() && *relative.begin() != "..";
}

std::string to_uri(const fs::path& path) {
  const std::unique_ptr<char, decltype(&g_free)> uri(
      g_filename_to_uri(path.c_str(), nullptr, nullptr), g_free);
  return uri ? std::string(uri.get()) : std::string{};
}

const char* document_language(const fs::path& path,
                              std::optional<plainroot_source_language_v1> mode = {}) {
  const auto& bytes = path.native();
  switch (mode ? *mode : plainroot_source_detect_language_v1(bytes.data(), bytes.size(), nullptr, 0)) {
    case PLAINROOT_SOURCE_C: return "c";
    case PLAINROOT_SOURCE_CPP: return "cpp";
    default: return nullptr;
  }
}

fs::path path_from_uri(const char* uri, const fs::path& root) {
  if (!uri) return {};
  char* raw_host = nullptr;
  const std::unique_ptr<char, decltype(&g_free)> filename(
      g_filename_from_uri(uri, &raw_host, nullptr), g_free);
  const std::unique_ptr<char, decltype(&g_free)> host(raw_host, g_free);
  if (!filename || (host && *host.get())) return {};
  std::error_code error;
  const auto canonical = fs::canonical(filename.get(), error);
  if (error || !under(root, canonical) || !document_language(canonical) ||
      !fs::is_regular_file(canonical, error))
    return {};
  const auto size = fs::file_size(canonical, error);
  return !error && size <= ClangdClient::document_limit ? canonical : fs::path{};
}

}  // namespace

LspStatus ClangdClient::start(const fs::path& root, const fs::path& compile_directory,
                             std::stop_token stop, std::string executable) {
  close();
  if (stop.stop_requested()) return LspStatus::canceled;
  std::error_code error;
  const auto canonical = fs::canonical(root, error);
  if (error || !fs::is_directory(canonical, error)) return LspStatus::ineligible;
  const auto config = fs::canonical(compile_directory, error);
  if (error || !under(canonical, config)) return LspStatus::ineligible;
  const auto database = fs::canonical(config / "compile_commands.json", error);
  if (error || !under(canonical, database) || !fs::is_regular_file(database, error))
    return LspStatus::ineligible;
  const auto root_uri = to_uri(canonical);
  if (root_uri.empty()) return LspStatus::ineligible;
  if (starts_ >= 2) return LspStatus::unavailable;
  ++starts_;
  const auto status = transport_.start(canonical, {
      std::move(executable), "--log=error", "--enable-config=false", "--background-index=false",
      "--compile-commands-dir=" + config.string()});
  if (status != LspStatus::ok) return status;
  root_ = canonical;
  LspJson initialize(json_pack("{s:n,s:s,s:{s:{s:[s,s]},s:{s:{s:b}}}}",
      "processId", "rootUri", root_uri.c_str(),
      "capabilities", "general", "positionEncodings", "utf-8", "utf-16",
      "textDocument", "publishDiagnostics", "versionSupport", 1), json_decref);
  LspJson response(nullptr, json_decref);
  const auto initialized = request("initialize", initialize.get(), response, stop);
  if (initialized != LspStatus::ok) {
    close();
    return initialized;
  }
  auto* capabilities = json_object_get(response.get(), "capabilities");
  if (!json_is_object(capabilities)) {
    close();
    return LspStatus::protocol_error;
  }
  encoding_ = PositionEncoding::utf16;
  if (const char* declared = str(capabilities, "positionEncoding")) {
    if (std::string_view(declared) == "utf-8") encoding_ = PositionEncoding::utf8;
    else if (std::string_view(declared) != "utf-16") {
      close();
      return LspStatus::protocol_error;
    }
  }
  LspJson empty(json_object(), json_decref);
  return notify("initialized", empty.get(), stop);
}

void ClangdClient::close() noexcept {
  transport_.close();
  root_.clear();
  file_.clear();
  uri_.clear();
  document_mode_ = {};
  text_.clear();
  diagnostics_.reset();
  version_ = 0;
  next_id_ = 1;
}

LspStatus ClangdClient::notify(const char* method, const json_t* params, std::stop_token stop) {
  if (!params) return LspStatus::rejected;
  LspJson message(json_pack("{s:s,s:s,s:O}", "jsonrpc", "2.0",
                           "method", method, "params", params), json_decref);
  const auto result = transport_.send(message.get(), LspClock::now() + write_timeout, stop);
  if (result != LspStatus::ok) close();
  return result;
}

LspStatus ClangdClient::receive(LspJson& message, LspClock::time_point deadline, std::stop_token stop) {
  if (stop.stop_requested() || LspClock::now() >= deadline) {
    const auto reason = stop.stop_requested() ? LspStatus::canceled : LspStatus::timed_out;
    close();
    return reason;
  }
  const auto status = transport_.receive(message, deadline, stop);
  if (status != LspStatus::ok) {
    close();
    return status;
  }
  const char* jsonrpc = str(message.get(), "jsonrpc");
  if (!jsonrpc || std::string_view(jsonrpc) != "2.0") {
    close();
    return LspStatus::protocol_error;
  }
  if (const char* method = str(message.get(), "method")) {
    if (const auto* peer_id = json_object_get(message.get(), "id")) {
      LspJson error(json_pack("{s:s,s:O,s:{s:i,s:s}}",
          "jsonrpc", "2.0", "id", peer_id,
          "error", "code", -32601, "message", "Method not supported"), json_decref);
      const auto sent = transport_.send(error.get(), deadline, stop);
      if (sent != LspStatus::ok) {
        close();
        return sent;
      }
    } else if (std::string_view(method) == "textDocument/publishDiagnostics") {
      handle_diagnostics(json_object_get(message.get(), "params"));
    }
  }
  return LspStatus::ok;
}

LspStatus ClangdClient::request(const char* method, const json_t* params,
                               LspJson& response, std::stop_token stop) {
  if (!params) return LspStatus::rejected;
  const auto id = next_id_++;
  LspJson message(json_pack("{s:s,s:I,s:s,s:O}", "jsonrpc", "2.0", "id", id,
                           "method", method, "params", params), json_decref);
  const auto deadline = LspClock::now() + request_timeout;
  const auto sent = transport_.send(message.get(), deadline, stop);
  if (sent != LspStatus::ok) {
    close();
    return sent;
  }
  while (true) {
    const auto result = receive(message, deadline, stop);
    if (result != LspStatus::ok) return result;
    if (json_object_get(message.get(), "method")) continue;
    const auto* incoming = json_object_get(message.get(), "id");
    if (!json_is_integer(incoming) || json_integer_value(incoming) != id) continue;
    auto* body = json_object_get(message.get(), "result");
    if (!body) {
      if (json_is_object(json_object_get(message.get(), "error"))) return LspStatus::rejected;
      close();
      return LspStatus::protocol_error;
    }
    response.reset(json_incref(body));
    return LspStatus::ok;
  }
}

LspStatus ClangdClient::set_document(const fs::path& path, std::string_view text,
                                     std::stop_token stop, std::optional<plainroot_source_language_v1> mode) {
  if (!running()) return LspStatus::closed;
  std::error_code error;
  const auto canonical = fs::canonical(path, error);
  const auto* language = error || !document_language(canonical) ? nullptr : document_language(canonical, mode);
  if (!language || !under(root_, canonical) || !fs::is_regular_file(canonical, error) ||
      text.size() > document_limit || (!text.empty() && !g_utf8_validate(text.data(), text.size(), nullptr))) {
    const auto status = clear_document(stop);
    return status == LspStatus::ok ? LspStatus::ineligible : status;
  }
  const auto uri = to_uri(canonical);
  if (uri.empty()) return LspStatus::ineligible;
  const bool opening = canonical != file_ || document_mode_ != language;
  if (!opening && text == text_) return LspStatus::ok;
  if (opening) {
    const auto status = clear_document(stop);
    if (status != LspStatus::ok) return status;
  }
  std::string copy(text);
  LspJson body(json_stringn(copy.data(), copy.size()), json_decref);
  if (!body) return LspStatus::rejected;
  const auto version = ++version_;
  LspJson params(opening
      ? json_pack("{s:{s:s,s:s,s:I,s:O}}",
                  "textDocument", "uri", uri.c_str(), "languageId", language, "version", version, "text", body.get())
      : json_pack("{s:{s:s,s:I},s:[{s:O}]}",
                  "textDocument", "uri", uri.c_str(), "version", version, "contentChanges", "text", body.get()),
      json_decref);
  const auto status = notify(opening ? "textDocument/didOpen" : "textDocument/didChange", params.get(), stop);
  if (status != LspStatus::ok) return status;
  file_ = canonical;
  uri_ = uri;
  document_mode_ = language;
  text_ = std::move(copy);
  diagnostics_.reset();
  return LspStatus::ok;
}

LspStatus ClangdClient::clear_document(std::stop_token stop) {
  if (uri_.empty()) return LspStatus::ok;
  LspJson params(json_pack("{s:{s:s}}", "textDocument", "uri", uri_.c_str()), json_decref);
  const auto status = notify("textDocument/didClose", params.get(), stop);
  file_.clear();
  uri_.clear();
  document_mode_ = {};
  text_.clear();
  diagnostics_.reset();
  return status;
}

void ClangdClient::handle_diagnostics(const json_t* params) {
  const auto* uri = str(params, "uri");
  const auto* version = json_object_get(params, "version");
  auto* entries = json_object_get(params, "diagnostics");
  if (uri_.empty() || !uri || uri_ != uri || !json_is_integer(version) ||
      json_integer_value(version) != version_ || !json_is_array(entries))
    return;
  diagnostics_.emplace();
  for (size_t index = 0; index < result_limit && index < json_array_size(entries); ++index) {
    auto* entry = json_array_get(entries, index);
    const auto* message = str(entry, "message");
    auto* range = json_object_get(entry, "range");
    const auto begin = parse_position(json_object_get(range, "start"));
    const auto end = parse_position(json_object_get(range, "end"));
    if (!message || !begin || !end) continue;
    const auto from = from_lsp_position(text_, *begin, encoding_);
    const auto to = from_lsp_position(text_, *end, encoding_);
    if (!from || !to || *from > *to) continue;
    const auto severity = json_integer_value(json_object_get(entry, "severity"));
    if (json_string_length(json_object_get(entry, "message")) > message_limit) continue;
    diagnostics_->push_back({*from, *to, severity >= 1 && severity <= 4 ? static_cast<unsigned>(severity) : 0, message});
  }
}

LspStatus ClangdClient::diagnostics(std::vector<ClangdDiagnostic>& output, std::stop_token stop) {
  output.clear();
  if (uri_.empty()) return LspStatus::ineligible;
  const auto deadline = LspClock::now() + request_timeout;
  LspJson message(nullptr, json_decref);
  while (!diagnostics_) {
    const auto status = receive(message, deadline, stop);
    if (status != LspStatus::ok) return status;
  }
  if (stop.stop_requested()) return LspStatus::canceled;
  output = *diagnostics_;
  return LspStatus::ok;
}

LspJson ClangdClient::position_params(size_t offset) const {
  const auto position = to_lsp_position(text_, offset, encoding_);
  if (!position || uri_.empty()) return LspJson(nullptr, json_decref);
  return LspJson(json_pack("{s:{s:s},s:{s:I,s:I}}", "textDocument", "uri", uri_.c_str(),
      "position", "line", static_cast<json_int_t>(position->line),
      "character", static_cast<json_int_t>(position->character)), json_decref);
}

LspStatus ClangdClient::complete(size_t offset, std::vector<ClangdCompletion>& output, std::stop_token stop) {
  output.clear();
  auto params = position_params(offset);
  if (!params) return LspStatus::ineligible;
  LspJson response(nullptr, json_decref);
  const auto status = request("textDocument/completion", params.get(), response, stop);
  if (status != LspStatus::ok) return status;
  if (json_is_null(response.get())) return LspStatus::ok;
  const auto* items = json_is_array(response.get()) ? response.get() : json_object_get(response.get(), "items");
  if (!json_is_array(items)) return LspStatus::protocol_error;
  for (size_t i = 0; i < result_limit && i < json_array_size(items); ++i) {
    const auto* item = json_array_get(items, i);
    const auto* label = json_object_get(item, "label");
    if (!json_is_string(label) || json_string_length(label) > message_limit) continue;
    ClangdCompletion completion{json_string_value(label), std::nullopt};
    const auto* format = json_object_get(item, "insertTextFormat");
    if ((!format || json_integer_value(format) == 1) &&
        !json_array_size(json_object_get(item, "additionalTextEdits")) &&
        !json_object_get(item, "command")) {
      const auto* edit = json_object_get(item, "textEdit");
      const auto* range = json_object_get(edit, "range");
      const auto* text = json_object_get(edit, "newText");
      const auto begin = parse_position(json_object_get(range, "start"));
      const auto end = parse_position(json_object_get(range, "end"));
      if (begin && end && json_is_string(text) && json_string_length(text) <= message_limit) {
        const auto from = from_lsp_position(text_, *begin, encoding_);
        const auto to = from_lsp_position(text_, *end, encoding_);
        if (from && to && *from <= offset && offset <= *to && begin->line == end->line)
          completion.edit = ClangdCompletion::Edit{*from, *to, json_string_value(text)};
      }
    }
    output.push_back(std::move(completion));
  }
  return LspStatus::ok;
}

LspStatus ClangdClient::definition(size_t offset, std::optional<ClangdDefinition>& output,
                                   std::stop_token stop) {
  output.reset();
  auto params = position_params(offset);
  if (!params) return LspStatus::ineligible;
  LspJson response(nullptr, json_decref);
  const auto status = request("textDocument/definition", params.get(), response, stop);
  if (status != LspStatus::ok) return status;
  const bool array = json_is_array(response.get());
  for (size_t i = 0; i < result_limit && i < (array ? json_array_size(response.get()) : 1); ++i) {
    const auto* entry = array ? json_array_get(response.get(), i) : response.get();
    const char* uri = str(entry, "uri");
    const auto* range = json_object_get(entry, uri ? "range" : "targetSelectionRange");
    if (!uri) uri = str(entry, "targetUri");
    const auto position = parse_position(json_object_get(range, "start"));
    if (!position) continue;
    auto target = path_from_uri(uri, root_);
    if (target.empty()) continue;
    output = ClangdDefinition{std::move(target), *position, encoding_};
    break;
  }
  return LspStatus::ok;
}

}  // namespace plainroot::ide
