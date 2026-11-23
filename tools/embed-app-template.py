"""Embed the checked-in application template into the IDE executable."""

from pathlib import Path
import sys


def main():
    output, template_root, *sources = map(Path, sys.argv[1:])
    entries = []
    for source in sources:
        relative_path = source.resolve().relative_to(template_root.resolve()).as_posix()
        content = source.read_text(encoding="utf-8")
        if ')plainroot"' in content:
            raise ValueError(f"Reserved C++ raw string delimiter in {relative_path}")
        entries.append(
            f'    {{"{relative_path.removesuffix(".in")}", R"plainroot({content})plainroot"}},\n'
        )

    output.write_text(
        "// Generated from templates/plainroot-app.\n"
        "#pragma once\n\n"
        "#include <string_view>\n"
        "#include <utility>\n\n"
        "namespace plainroot::ide {\n"
        "inline constexpr std::pair<std::string_view, std::string_view> app_template_files[] = {\n"
        + "".join(entries)
        + "};\n}  // namespace plainroot::ide\n",
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
