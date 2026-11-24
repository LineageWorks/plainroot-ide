#pragma once

#include <string_view>

namespace plainroot::ide {

enum class DocumentOwner { none, designer, modeler };
DocumentOwner document_owner(std::string_view path, std::string_view bytes);
const char* owner_program(DocumentOwner owner);

}  // namespace plainroot::ide
