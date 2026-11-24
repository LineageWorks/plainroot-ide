#pragma once

#include "document_owner.hpp"
#include "interactive_process.hpp"

#include <jansson.h>

#include <memory>
#include <optional>
#include <variant>

namespace plainroot::ide {

using OwnerDocumentId = std::variant<json_int_t, std::string>;

struct OwnerItem {
  json_int_t id;
  std::string name;
  std::string kind;
};

struct OwnerSelection {
  OwnerDocumentId document;
  json_int_t revision;
  size_t offset;
  std::optional<size_t> next;
  std::vector<OwnerItem> items;
};

struct OwnerRename {
  std::string request;
  OwnerDocumentId document;
  json_int_t revision;
  OwnerItem item;
  std::string name;
};

enum class OwnerDecision { pending, accepted, rejected, stale, invalid };

std::optional<OwnerRename> draft_owner_rename(const OwnerSelection& selection, size_t item,
                                             std::string_view name);

class OwnerMcp {
 public:
  ~OwnerMcp();
  ChannelStatus connect(DocumentOwner owner, const std::filesystem::path& directory,
                        const std::filesystem::path& socket, std::stop_token stop = {},
                        std::string executable = {});
  ChannelStatus read_selection(size_t offset, OwnerSelection& selection, std::stop_token stop = {});
  ChannelStatus propose(const OwnerRename& draft, OwnerDecision& decision, std::stop_token stop = {});
  ChannelStatus decision(std::string_view request, OwnerDecision& decision, std::stop_token stop = {});

 private:
  using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
  ChannelStatus send(const json_t* message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus receive(Json& message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus request(const char* method, const json_t* params, Json& response, std::stop_token stop);
  ChannelStatus tool(const char* name, const json_t* arguments, Json& response, std::stop_token stop);
  ChannelStatus proposal_tool(const char* name, const json_t* arguments, std::string_view request_id,
                              OwnerDecision& decision, std::stop_token stop);

  InteractiveProcess process_;
  DocumentOwner owner_ = DocumentOwner::none;
  json_int_t request_id_ = 0;
  std::string input_;
};

}  // namespace plainroot::ide
