#include "document_owner.hpp"

#include <jansson.h>

#include <memory>

namespace plainroot::ide {

DocumentOwner document_owner(std::string_view path, std::string_view bytes) {
  if (path.ends_with(".model.json")) return DocumentOwner::modeler;
  if (path.ends_with(".design.json")) return DocumentOwner::designer;
  const auto first = bytes.find_first_not_of(" \r\n\t");
  if (bytes.size() > 1024 * 1024 || first == bytes.npos || bytes[first] != '{') return DocumentOwner::none;
  const std::unique_ptr<json_t, decltype(&json_decref)> object(
      json_loadb(bytes.data(), bytes.size(), 0, nullptr), json_decref);
  const auto* root = object.get();
  if (json_is_integer(json_object_get(root, "schemaVersion")) &&
      json_is_string(json_object_get(root, "documentId")) && json_is_array(json_object_get(root, "views")))
    return DocumentOwner::modeler;
  if (json_is_integer(json_object_get(root, "version")) &&
      json_is_integer(json_object_get(root, "next_id")) &&
      (json_is_array(json_object_get(root, "nodes")) || json_is_array(json_object_get(root, "views"))))
    return DocumentOwner::designer;
  return DocumentOwner::none;
}

const char* owner_program(DocumentOwner owner) {
  switch (owner) {
    case DocumentOwner::designer: return "plainroot-designer";
    case DocumentOwner::modeler: return "plainroot-modeler";
    default: return nullptr;
  }
}

}  // namespace plainroot::ide
