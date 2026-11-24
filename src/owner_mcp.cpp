#include "owner_mcp.hpp"

#include <glib.h>

#include <array>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
using namespace std::chrono_literals;
constexpr size_t frame_limit = 128 * 1024;
constexpr size_t page_size = 8;
constexpr size_t maximum_offset = 65536;
constexpr size_t name_limit = 160;

struct Tools {
  const char* read;
  const char* propose;
  const char* status;
};

Tools names(DocumentOwner owner) {
  return owner == DocumentOwner::designer
      ? Tools{"designer_read", "designer_propose", "designer_proposal_status"}
      : Tools{"modeler_read", "modeler_propose", "modeler_proposal_status"};
}

std::string_view text(const json_t* object, const char* field) {
  const auto* value = json_object_get(object, field);
  const auto* string = json_string_value(value);
  return string ? std::string_view(string, json_string_length(value)) : std::string_view{};
}

bool positive(const json_t* value) {
  return json_is_integer(value) && json_integer_value(value) > 0;
}

bool available_socket(const fs::path& path) {
  struct stat parent{}, socket{};
  return path.is_absolute() && path.native().size() < 108 &&
      !lstat(path.parent_path().c_str(), &parent) && S_ISDIR(parent.st_mode) &&
      parent.st_uid == geteuid() && !(parent.st_mode & 0077) &&
      !lstat(path.c_str(), &socket) && S_ISSOCK(socket.st_mode) &&
      socket.st_uid == geteuid() && !(socket.st_mode & 0077);
}

bool has_tool(const json_t* list, const char* name, bool readonly) {
  for (size_t i = 0; i < json_array_size(list) && i < 32; ++i) {
    const auto* item = json_array_get(list, i);
    if (text(item, "name") != name ||
        text(json_object_get(item, "inputSchema"), "type") != "object") continue;
    const auto* hint = json_object_get(json_object_get(item, "annotations"), "readOnlyHint");
    return readonly ? json_is_true(hint) : !json_is_true(hint);
  }
  return false;
}

Json document_value(const OwnerDocumentId& id) {
  if (const auto* number = std::get_if<json_int_t>(&id)) return Json(json_integer(*number), json_decref);
  const auto& value = std::get<std::string>(id);
  return Json(json_stringn(value.data(), value.size()), json_decref);
}

}  // namespace

std::optional<OwnerRename> draft_owner_rename(const OwnerSelection& selection, size_t item,
                                             std::string_view name) {
  if (item >= selection.items.size() || name.empty() || name.size() > name_limit ||
      name.find_first_not_of(" \t\r\n") == name.npos || name.find_first_of("\r\n\t") != name.npos ||
      name.contains('\0') || !g_utf8_validate(name.data(), name.size(), nullptr) ||
      name == selection.items[item].name)
    return {};
  const std::unique_ptr<gchar, decltype(&g_free)> request(g_uuid_string_random(), g_free);
  if (!request) return {};
  return OwnerRename{request.get(), selection.document, selection.revision, selection.items[item], std::string(name)};
}

OwnerMcp::~OwnerMcp() { process_.close(50ms); }

ChannelStatus OwnerMcp::connect(DocumentOwner owner, const fs::path& directory, const fs::path& socket,
                                std::stop_token stop, std::string executable) {
  process_.close();
  owner_ = DocumentOwner::none;
  request_id_ = 0;
  input_.clear();
  if (stop.stop_requested()) return ChannelStatus::canceled;
  if (!owner_program(owner) || !available_socket(socket)) return ChannelStatus::closed;
  if (executable.empty()) executable = owner_program(owner);
  auto result = process_.start(directory, {std::move(executable), "--mcp-stdio", socket.string()});
  if (result != ChannelStatus::ok) return result;

  const Json initialize(json_pack("{s:s,s:{},s:{s:s,s:s}}", "protocolVersion", "2025-11-25",
      "capabilities", "clientInfo", "name", "plainroot-ide", "version", "0.1.0"), json_decref);
  Json reply(nullptr, json_decref);
  result = request("initialize", initialize.get(), reply, stop);
  if (result != ChannelStatus::ok) return result;
  const auto version = text(reply.get(), "protocolVersion");
  if ((version != "2025-11-25" && version != "2025-06-18") ||
      text(json_object_get(reply.get(), "serverInfo"), "name") != owner_program(owner) ||
      !json_is_object(json_object_get(json_object_get(reply.get(), "capabilities"), "tools")))
    return ChannelStatus::protocol_error;

  const Json initialized(json_pack("{s:s,s:s}",
      "jsonrpc", "2.0", "method", "notifications/initialized"), json_decref);
  result = send(initialized.get(), ChannelClock::now() + 1s, stop);
  if (result != ChannelStatus::ok) return result;
  result = request("tools/list", nullptr, reply, stop);
  if (result != ChannelStatus::ok) return result;
  const auto* tools = json_object_get(reply.get(), "tools");
  const auto supported = names(owner);
  if (!has_tool(tools, supported.read, true) || !has_tool(tools, supported.propose, false) ||
      !has_tool(tools, supported.status, true))
    return ChannelStatus::ineligible;
  owner_ = owner;
  return ChannelStatus::ok;
}

ChannelStatus OwnerMcp::read_selection(size_t offset, OwnerSelection& selection, std::stop_token stop) {
  if (offset >= maximum_offset) return ChannelStatus::ineligible;
  const Json args(json_pack("{s:I,s:I}", "offset", static_cast<json_int_t>(offset),
      "limit", static_cast<json_int_t>(page_size)), json_decref);
  Json response(nullptr, json_decref);
  const auto status = tool(names(owner_).read, args.get(), response, stop);
  if (status != ChannelStatus::ok) return status;
  const auto designer = owner_ == DocumentOwner::designer;
  const auto* id = json_object_get(response.get(), "documentId");
  const auto* revision = json_object_get(response.get(), designer ? "baseRevision" : "revision");
  const auto* items = json_object_get(response.get(), designer ? "nodes" : "elements");
  if (!positive(revision) || !json_is_array(items) || json_array_size(items) > page_size)
    return ChannelStatus::protocol_error;
  OwnerDocumentId document;
  if (designer && positive(id)) document = json_integer_value(id);
  else if (!designer && json_is_string(id) && json_string_length(id) && json_string_length(id) <= 256)
    document = std::string(json_string_value(id), json_string_length(id));
  else return ChannelStatus::protocol_error;

  OwnerSelection parsed{std::move(document), json_integer_value(revision), offset, {}, {}};
  for (size_t i = 0; i < json_array_size(items); ++i) {
    const auto* item = json_array_get(items, i);
    const auto* item_id = json_object_get(item, "id");
    const auto name = text(item, designer ? "label" : "name");
    const auto kind = text(item, "kind");
    if (!positive(item_id) || !json_is_string(json_object_get(item, designer ? "label" : "name")) ||
        !json_is_string(json_object_get(item, "kind")) || name.size() > 4096 || name.contains('\0') ||
        kind.size() > 128 || kind.contains('\0'))
      return ChannelStatus::protocol_error;
    parsed.items.push_back({json_integer_value(item_id), std::string(name), std::string(kind)});
  }
  if (designer) {
    const auto* next = json_object_get(response.get(), "nextOffset");
    if (positive(next) && json_integer_value(next) == static_cast<json_int_t>(offset + parsed.items.size()) &&
        !parsed.items.empty() && offset + parsed.items.size() < maximum_offset)
      parsed.next = offset + parsed.items.size();
  } else {
    const auto* total = json_object_get(response.get(), "elementCount");
    if (positive(total) && json_integer_value(total) > static_cast<json_int_t>(offset + page_size) &&
        parsed.items.size() == page_size && offset + page_size < maximum_offset)
      parsed.next = offset + page_size;
  }
  selection = std::move(parsed);
  return ChannelStatus::ok;
}

ChannelStatus OwnerMcp::propose(const OwnerRename& draft, OwnerDecision& decision, std::stop_token stop) {
  const auto designer = owner_ == DocumentOwner::designer;
  const auto id = document_value(draft.document);
  const Json args(json_pack("{s:s,s:O,s:I,s:[{s:s,s:I,s:s}]}",
      "requestId", draft.request.c_str(), "documentId", id.get(), "baseRevision", draft.revision,
      "edits", "kind", "rename", designer ? "nodeId" : "elementId", draft.item.id,
      designer ? "label" : "name", draft.name.c_str()), json_decref);
  if (!args) return ChannelStatus::protocol_error;
  if (!designer && json_object_set_new(args.get(), "summary", json_string(draft.name.c_str())))
    return ChannelStatus::protocol_error;
  return proposal_tool(names(owner_).propose, args.get(), draft.request, decision, stop);
}

ChannelStatus OwnerMcp::decision(std::string_view request_id, OwnerDecision& decision, std::stop_token stop) {
  const Json args(json_object(), json_decref);
  if (!args || json_object_set_new(args.get(), "requestId", json_stringn(request_id.data(), request_id.size())))
    return ChannelStatus::protocol_error;
  return proposal_tool(names(owner_).status, args.get(), request_id, decision, stop);
}

ChannelStatus OwnerMcp::proposal_tool(const char* name, const json_t* arguments, std::string_view request_id,
                                     OwnerDecision& decision, std::stop_token stop) {
  Json response(nullptr, json_decref);
  const auto status = tool(name, arguments, response, stop);
  if (status != ChannelStatus::ok) return status;
  if (text(response.get(), "requestId") != request_id) return ChannelStatus::protocol_error;
  const auto value = text(response.get(), "status");
  if (value == "pending") decision = OwnerDecision::pending;
  else if (value == "accepted") decision = OwnerDecision::accepted;
  else if (value == "rejected") decision = OwnerDecision::rejected;
  else if (value == "stale") decision = OwnerDecision::stale;
  else if (value == "invalid") decision = OwnerDecision::invalid;
  else return ChannelStatus::protocol_error;
  return ChannelStatus::ok;
}

ChannelStatus OwnerMcp::tool(const char* name, const json_t* arguments, Json& response, std::stop_token stop) {
  if (owner_ == DocumentOwner::none) return ChannelStatus::closed;
  const Json params(json_pack("{s:s,s:O}", "name", name, "arguments", arguments), json_decref);
  if (!params) return ChannelStatus::protocol_error;
  Json result(nullptr, json_decref);
  const auto status = request("tools/call", params.get(), result, stop);
  if (status != ChannelStatus::ok) return status;
  if (json_is_true(json_object_get(result.get(), "isError"))) return ChannelStatus::rejected;
  auto* data = json_object_get(result.get(), "structuredContent");
  if (!json_is_object(data)) return ChannelStatus::protocol_error;
  response.reset(json_incref(data));
  return ChannelStatus::ok;
}

ChannelStatus OwnerMcp::request(const char* method, const json_t* params, Json& response, std::stop_token stop) {
  const auto id = ++request_id_;
  const Json message(json_pack("{s:s,s:I,s:s}", "jsonrpc", "2.0", "id", id, "method", method), json_decref);
  if (!message || (params && json_object_set(message.get(), "params", const_cast<json_t*>(params))))
    return ChannelStatus::protocol_error;
  const auto deadline = ChannelClock::now() + 3s;
  auto result = send(message.get(), deadline, stop);
  if (result != ChannelStatus::ok) return result;
  result = receive(response, deadline, stop);
  if (result == ChannelStatus::timed_out || result == ChannelStatus::canceled) {
    const Json cancel(json_pack("{s:s,s:s,s:{s:I}}", "jsonrpc", "2.0", "method",
        "notifications/cancelled", "params", "requestId", id), json_decref);
    (void)send(cancel.get(), ChannelClock::now() + 50ms, {});
  }
  if (result != ChannelStatus::ok) return result;
  const auto* reply_id = json_object_get(response.get(), "id");
  if (text(response.get(), "jsonrpc") != "2.0" || !json_is_integer(reply_id) ||
      json_integer_value(reply_id) != id) return ChannelStatus::protocol_error;
  if (json_is_object(json_object_get(response.get(), "error"))) return ChannelStatus::rejected;
  auto* body = json_object_get(response.get(), "result");
  if (!json_is_object(body)) return ChannelStatus::protocol_error;
  response.reset(json_incref(body));
  return ChannelStatus::ok;
}

ChannelStatus OwnerMcp::send(const json_t* message, ChannelClock::time_point deadline, std::stop_token stop) {
  const std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(message, JSON_COMPACT), std::free);
  if (!encoded) return ChannelStatus::protocol_error;
  std::string line(encoded.get());
  if (line.size() > frame_limit) return ChannelStatus::protocol_error;
  line.push_back('\n');
  return process_.write(line, deadline, stop);
}

ChannelStatus OwnerMcp::receive(Json& message, ChannelClock::time_point deadline, std::stop_token stop) {
  while (!stop.stop_requested()) {
    const auto end = input_.find('\n');
    if (end != input_.npos) {
      if (end > frame_limit) return ChannelStatus::protocol_error;
      message.reset(json_loadb(input_.data(), end, JSON_REJECT_DUPLICATES, nullptr));
      input_.erase(0, end + 1);
      return json_is_object(message.get()) ? ChannelStatus::ok : ChannelStatus::protocol_error;
    }
    if (input_.size() > frame_limit) return ChannelStatus::protocol_error;
    std::array<char, 8192> chunk;
    size_t count = 0;
    const auto status = process_.read(chunk, count, deadline, stop);
    if (status != ChannelStatus::ok) return status;
    input_.append(chunk.data(), count);
  }
  return ChannelStatus::canceled;
}

}  // namespace plainroot::ide
