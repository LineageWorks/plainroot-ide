# Plainroot IDE source operations

The IDE uses the same Plainroot Source C API as the Markdown viewer. Every
row below supports normal UTF-8 editing and highlighting. The detection
column lists representative identifiers, aliases, and file names. Unrecognized
files open as plain text.

| Mode | Detection | Automatic indentation | IDE operation |
| --- | --- | --- | --- |
| C | `.c`, `c` | Blocks and delimiters | Meson build diagnostics and optional clangd diagnostics, completion, and definition |
| C++ | `.cpp`, `.cxx`, `.cc`, `.C`, `.hpp`, `.h`, `c++` | Blocks and delimiters | Meson build diagnostics and optional clangd diagnostics, completion, and definition |
| Meson | `meson.build`, `meson.options`, `meson_options.txt` | Delimiters and condition or loop blocks | Selected project profile configure diagnostics |
| Bash | `.sh`, `.bash`, Bash or sh shebang, `shell` | Delimiters and common shell blocks | **Check Saved File** with Bash syntax mode |
| Python | `.py`, `.pyw`, `.python`, Python shebang | Delimiters and suite headers | **Check Saved File** with the selected Python interpreter |
| Lua | `.lua`, Lua shebang | Delimiters and common Lua blocks | **Check Lua Syntax** with luac. Each application owns its data and schema checks. |
| Just | `Justfile`, `.justfile`, `.just` | Recipe bodies | **Run Just Recipe** executes the named recipe from the selected Justfile |
| CSS | `.css` | Blocks and delimiters | **Check Plainroot CSS** validates the in-memory buffer with the Toolkit UI stylesheet loader |
| Markdown | `.md`, `.mkd`, `.markdown` | Standard Enter | Source highlighting and unsaved rendered preview with shared fence highlighting |
| JSON | `.json` | Standard Enter | **Check JSON** reports the parser line and column. **Format JSON** changes whitespace in one edit. |
| GLSL | `.glsl`, `.vert`, `.frag`, `.comp`, `.geom`, `.tesc`, `.tese` | Blocks and delimiters | **Check Saved File** compiles the shader with glslc and reports compiler diagnostics |
| XML | `.xml` | Standard Enter | Tag, attribute, and comment highlighting |
| YAML | `.yaml`, `.yml` | Standard Enter | Mapping, block sequence, and quoted scalar highlighting |
| gettext | `.po`, `.pot` | Standard Enter | **Check Saved File** validates messages and format strings with msgfmt |
| INI and packaged data | `.ini`, `.desktop`, `.service`, `.socket`, `.timer`, `.target`, `.mount`, `.path`, corresponding `.in` templates | Standard Enter | Section and key highlighting |
| Make | `Makefile`, `GNUmakefile`, `.mk` | Standard Enter | Target, variable, and comment highlighting |
| CMake | `CMakeLists.txt`, `.cmake` | Standard Enter | Common commands, variables, strings, and comments |

**Document Language** can apply an explicit mode to any ordinary document.
**Automatic** uses C for a `.h` paired only with a same-name `.c` sibling and
uses C++ for ambiguous headers otherwise. It uses a recognized shebang when
no filename mode matches. A change to the selected C/C++ mode reopens the
eligible document with its new language ID in an enabled clangd session.

Bash, Python, and Lua checks parse the selected saved file without executing
its contents. Shader and gettext outputs go to the system null device. Just
runs the explicitly named recipe. Local JSON and CSS actions read the current
buffer. JSON formatting preserves the spelling of scalar values and keys,
including duplicates. Application-specific JSON validation and migrations
belong to the application that owns the document.

The IDE tests exercise each available command with the real tool, check scope
and cancellation, and cover whitespace-only JSON formatting, parser error
locations, and the installed Plainroot stylesheet loader.

The Plainroot Source fixture suite checks highlighting, UTF-8 byte boundaries,
alias and filename detection, and callback cancellation. The fixtures model
the Dev Tools launcher, desktop staging scripts, IDE template generator,
Clock package, Toolkit showcase, project roadmaps, a packaged settings service,
Vulkan shaders, Wayland protocols, agent YAML, and app translation catalogs.
CMake and Make examples qualify syntax. Their project adapters have separate
gates. Lexer provenance and SHA-256 fixture hashes are recorded in Plainroot
Core.

- [Source API and qualification commands](https://github.com/LineageWorks/plainroot-core#source-languages)
- [Source fixture hashes](https://github.com/LineageWorks/plainroot-core/blob/main/tests/source-fixtures.sha256)

## Gate E verification

Configure against the staged Toolkit 0.22.15, UI 0.34.15, Source 0.1.2,
Markdown viewer 0.1.1, and editor-document 0.1.0 SDK. Run
`meson test -C build --print-errorlogs` with the staged libraries on the
loader path. All 14 IDE tests passed with clangd 22.1.3, Bash 5.3, Python
3.14.6, Lua 5.4.8, Just 1.50, glslc 2025.4, and gettext 1.0. The clangd
fixture covers ordinary C and C++ projects. The worker test counted one
oversized submission and zero additional parser scans. The installed
Markdown viewer fence fixture compared the highlighted C++ ranges against
Plainroot Source and exercised an alias-labeled Bash fence.

The staged application ran in the Plainroot debug session at 390×844 in
English, 768×1024 in German and Russian, and 1366×768 in Arabic and Hebrew.
Open a saved Bash script, enter **Language Tools**, run **Check Saved File**,
and confirm the syntax check result. Then open **Document Language** and
select **Plain Text**. At 390×844, End scrolled the menu to CMake and Enter
selected it. The saved-file check disappeared after applying each override.
