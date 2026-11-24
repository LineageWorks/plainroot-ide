#include "project.hpp"

namespace plainroot::ide {
namespace {

struct SourceNames {
  explicit SourceNames(bool cpp) : header(cpp ? "sample.hpp" : "sample.h"),
      sample(cpp ? "src/sample.cpp" : "src/sample.c"),
      main(cpp ? "src/main.cpp" : "src/main.c"),
      check(cpp ? "tests/check.cpp" : "tests/check.c") {}
  std::string header, sample, main, check;
};

void append_meson(const ProjectSpec& spec, const SourceNames& names, ProjectFiles& files) {
  const bool cpp = spec.language == Language::cpp;
  std::string meson = "project('" + spec.name + "', '" + (cpp ? "cpp" : "c") +
      "', version: '0.1.0', default_options: ['" + (cpp ? "cpp_std=c++23" : "c_std=c11") + "'])\n\n";
  meson += "headers = include_directories('include')\n";
  if (spec.kind == TargetKind::executable) {
    meson += "executable('" + spec.name + "', ['" + names.main + "', '" + names.sample +
        "'], include_directories: headers, install: true)\n";
    meson += "check = executable('" + spec.name + "-test', ['" + names.check + "', '" + names.sample +
        "'], include_directories: headers)\n";
  } else {
    const auto library = spec.kind == TargetKind::shared_library ? "shared_library" : "static_library";
    meson += std::string("sample = ") + library + "('" + spec.name + "', '" + names.sample +
        "', include_directories: headers, install: true)\n";
    meson += "install_headers('include/" + names.header + "', subdir: '" + spec.name + "')\n";
    meson += "import('pkgconfig').generate(sample, description: '" + spec.name +
        " sample library', subdirs: '" + spec.name + "')\n";
    meson += "check = executable('" + spec.name + "-test', '" + names.check +
        "', include_directories: headers, link_with: sample)\n";
  }
  meson += "test('sample', check)\n";
  files.push_back({"meson.build", std::move(meson)});
}

std::string pkgconfig(const ProjectSpec& spec, std::string_view prefix,
                      std::string_view libdir, std::string_view includedir) {
  return "prefix=" + std::string(prefix) + "\nlibdir=" + std::string(libdir) +
      "\nincludedir=" + std::string(includedir) + "/" + spec.name +
      "\n\nName: " + spec.name + "\nDescription: " + spec.name + " sample library\n" +
      "Version: 0.1.0\nCflags: -I\"${includedir}\"\nLibs: -L\"${libdir}\" -l" + spec.name + "\n";
}

void append_make(const ProjectSpec& spec, const SourceNames& names, ProjectFiles& files) {
  const bool cpp = spec.language == Language::cpp;
  const bool executable = spec.kind == TargetKind::executable;
  const bool shared = spec.kind == TargetKind::shared_library;
  const auto artifact = executable ? spec.name : "lib" + spec.name + (shared ? ".so" : ".a");
  const auto output = "build/" + artifact;
  const auto tool = cpp ? "$(CXX)" : "$(CC)";
  const auto flags = cpp ? "$(CXXFLAGS) -std=c++23" : "$(CFLAGS) -std=c11";
  std::string make = ".DEFAULT_GOAL := all\n.DELETE_ON_ERROR:\n"
      "prefix ?= /usr/local\nbindir ?= $(prefix)/bin\n"
      "libdir ?= $(prefix)/lib\nincludedir ?= $(prefix)/include\n\n"
      ".PHONY: all check install clean\nall: " + output + "\n\n";
  make += "build:\n\tmkdir -p $@\n\n";
  const auto object = [&](std::string_view name, const std::string& path, bool pic = false) {
    make += "build/" + std::string(name) + ": " + path + " include/" + names.header + " | build\n\t" +
        tool + " $(CPPFLAGS) -Iinclude " + flags + (pic ? " -fPIC" : "") + " -c $< -o $@\n\n";
  };
  object("sample.o", names.sample, shared);
  object("check.o", names.check);
  if (executable) object("main.o", names.main);
  const std::string link = std::string(tool) + " $(LDFLAGS)";
  if (executable) {
    make += output + ": build/main.o build/sample.o\n\t" + link + " -o $@ $^ $(LDLIBS)\n\n";
  } else if (shared) {
    make += output + ": build/sample.o\n\t" + link + " -shared -Wl,-soname," + artifact +
        " -o $@ $^ $(LDLIBS)\n\n";
  } else {
    make += output + ": build/sample.o\n\t$(AR) rcs $@ $^\n\n";
  }
  make += "build/check: build/check.o " + (executable ? std::string("build/sample.o") : output) +
      "\n\t" + link + (shared ? " -Wl,-rpath,'$$ORIGIN'" : "") +
      " -o $@ $^ $(LDLIBS)\n\ncheck: build/check\n\t./build/check\n\n";
  make += "install: " + output + "\n";
  if (executable) {
    make += "\tinstall -Dm755 " + output + " \"$(DESTDIR)$(bindir)/" + artifact + "\"\n";
  } else {
    make += "\tinstall -Dm644 " + output + " \"$(DESTDIR)$(libdir)/" + artifact + "\"\n";
    make += "\tinstall -Dm644 include/" + names.header + " \"$(DESTDIR)$(includedir)/" +
        spec.name + "/" + names.header + "\"\n";
    make += "\tsed -e 's|@PREFIX@|$(prefix)|g' -e 's|@LIBDIR@|$(libdir)|g' "
        "-e 's|@INCLUDEDIR@|$(includedir)|g' " + spec.name + ".pc.in > build/" + spec.name + ".pc\n";
    make += "\tinstall -Dm644 build/" + spec.name + ".pc \"$(DESTDIR)$(libdir)/pkgconfig/" +
        spec.name + ".pc\"\n";
    files.push_back({spec.name + ".pc.in", pkgconfig(spec, "@PREFIX@", "@LIBDIR@", "@INCLUDEDIR@")});
  }
  make += "\nclean:\n\trm -rf build\n";
  files.push_back({"Makefile", std::move(make)});
}

void append_cmake(const ProjectSpec& spec, const SourceNames& names, ProjectFiles& files) {
  const bool cpp = spec.language == Language::cpp;
  const bool executable = spec.kind == TargetKind::executable;
  const auto format = cpp ? "CXX" : "C";
  std::string cmake = "cmake_minimum_required(VERSION 3.20)\nproject(" + spec.name +
      " VERSION 0.1.0 LANGUAGES " + format + ")\n\n";
  cmake += "include(GNUInstallDirs)\nset(CMAKE_" + std::string(format) + "_STANDARD " +
      (cpp ? "23" : "11") + ")\nset(CMAKE_" + format + "_STANDARD_REQUIRED ON)\n\n";
  const auto check_name = spec.name + "-check";
  if (executable) {
    cmake += "add_executable(" + spec.name + " " + names.main + " " + names.sample + ")\n";
    cmake += "add_executable(" + check_name + " " + names.check + " " + names.sample + ")\n";
    cmake += "install(TARGETS " + spec.name + " RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})\n";
  } else {
    const auto type = spec.kind == TargetKind::shared_library ? "SHARED" : "STATIC";
    cmake += "add_library(" + spec.name + " " + type + " " + names.sample + ")\n";
    cmake += "add_executable(" + check_name + " " + names.check + ")\n";
    cmake += "target_link_libraries(" + check_name + " PRIVATE " + spec.name + ")\n";
    cmake += "install(TARGETS " + spec.name + " LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}\n"
        "  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})\n";
    cmake += "install(FILES include/" + names.header + " DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/" +
        spec.name + ")\n";
    cmake += "configure_file(" + spec.name + ".pc.in " + spec.name + ".pc @ONLY)\n";
    cmake += "install(FILES ${CMAKE_CURRENT_BINARY_DIR}/" + spec.name +
        ".pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)\n";
    files.push_back({spec.name + ".pc.in", pkgconfig(spec, "@CMAKE_INSTALL_PREFIX@",
        "@CMAKE_INSTALL_FULL_LIBDIR@", "@CMAKE_INSTALL_FULL_INCLUDEDIR@")});
  }
  cmake += "target_include_directories(" + spec.name + " PRIVATE include)\n";
  cmake += "target_include_directories(" + check_name + " PRIVATE include)\n";
  cmake += "\nenable_testing()\nadd_test(NAME sample COMMAND " + check_name + ")\n";
  files.push_back({"CMakeLists.txt", std::move(cmake)});
}

}  // namespace

void append_native_project_files(const ProjectSpec& spec, ProjectFiles& files) {
  const SourceNames names(spec.language == Language::cpp);
  files.push_back({"include/" + names.header, "#pragma once\n\nint sample_answer(void);\n"});
  files.push_back({names.sample, "#include \"" + names.header + "\"\n\nint sample_answer(void) { return 42; }\n"});
  files.push_back({names.check, "#include \"" + names.header + "\"\n\nint main(void) { return sample_answer() != 42; }\n"});
  if (spec.kind == TargetKind::executable) {
    files.push_back({names.main, "#include \"" + names.header +
        "\"\n#include <stdio.h>\n\nint main(void) { printf(\"%d\\n\", sample_answer()); return 0; }\n"});
  }
  switch (spec.build_system) {
    case BuildSystem::meson: append_meson(spec, names, files); break;
    case BuildSystem::make: append_make(spec, names, files); break;
    case BuildSystem::cmake:
      files.front().content += "/build-cmake/\n/build-cmake-*/\n";
      append_cmake(spec, names, files);
      break;
  }
}

}  // namespace plainroot::ide
