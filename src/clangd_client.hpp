#pragma once

#include <plainroot/source/source.h>

#include "lsp_positions.hpp"
#include "lsp_transport.hpp"

#include <optional>
#include <string_view>

namespace plainroot::ide {

struct ClangdDiagnostic {
  size_t from;
  size_t to;
  unsigned severity;
  std::string message;
};

struct ClangdDefinition {
  std::filesystem::path path;
  LspPosition position;
  PositionEncoding encoding;
};

struct ClangdCompletion {
  struct Edit { size_t from; size_t to; std::string text; };
  std::string label;
  std::optional<Edit> edit;
};

/* The workbench owns opt-in and calls these serially from its worker.
 * Each instance represents one workspace and one open document. */
class ClangdClient {
 public:
  static constexpr size_t document_limit = 1024 * 1024;
  LspStatus start(const std::filesystem::path& root,
                  const std::filesystem::path& compile_directory,
                  std::stop_token stop = {}, std::string executable = "clangd");
  void close() noexcept;
  bool running() const noexcept { return transport_.running(); }
  PositionEncoding encoding() const noexcept { return encoding_; }
  LspStatus set_document(const std::filesystem::path& path, std::string_view text,
                         std::stop_token stop = {},
                         std::optional<plainroot_source_language_v1> mode = {});
  LspStatus clear_document(std::stop_token stop = {});
  LspStatus diagnostics(std::vector<ClangdDiagnostic>& output, std::stop_token stop = {});
  LspStatus complete(size_t offset, std::vector<ClangdCompletion>& items, std::stop_token stop = {});
  LspStatus definition(size_t offset, std::optional<ClangdDefinition>& output,
                       std::stop_token stop = {});

 private:
  LspStatus request(const char* method, const json_t* params, LspJson& response, std::stop_token stop);
  LspStatus notify(const char* method, const json_t* params, std::stop_token stop);
  LspStatus receive(LspJson& message, LspClock::time_point deadline, std::stop_token stop);
  void handle_diagnostics(const json_t* params);
  LspJson position_params(size_t offset) const;
  std::filesystem::path root_;
  std::filesystem::path file_;
  std::string uri_;
  std::string_view document_mode_;
  std::string text_;
  json_int_t version_ = 0;
  json_int_t next_id_ = 1;
  PositionEncoding encoding_ = PositionEncoding::utf16;
  unsigned starts_ = 0;
  std::optional<std::vector<ClangdDiagnostic>> diagnostics_;
  LspTransport transport_;
};

}  // namespace plainroot::ide
