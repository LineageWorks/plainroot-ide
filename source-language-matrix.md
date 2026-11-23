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
| Bash | `.sh`, `.bash`, Bash or sh shebang, `shell` | Delimiters and common shell blocks | Syntax highlighting |
| Python | `.py`, `.pyw`, `.python`, Python shebang | Delimiters and suite headers | Syntax highlighting |
| Lua | `.lua`, Lua shebang | Delimiters and common Lua blocks | Syntax highlighting |
| Just | `Justfile`, `.justfile`, `.just` | Recipe bodies | Recipe, interpolation, and shell body highlighting |
| CSS | `.css` | Blocks and delimiters | Selector, property, and value highlighting |
| Markdown | `.md`, `.mkd`, `.markdown` | Standard Enter | Source highlighting and unsaved rendered preview with shared fence highlighting |
| JSON | `.json` | Standard Enter | Syntax highlighting |
| GLSL | `.glsl`, `.vert`, `.frag`, `.comp`, `.geom`, `.tesc`, `.tese` | Blocks and delimiters | Shader syntax highlighting |
| XML | `.xml` | Standard Enter | Tag, attribute, and comment highlighting |
| YAML | `.yaml`, `.yml` | Standard Enter | Mapping, block sequence, and quoted scalar highlighting |
| gettext | `.po`, `.pot` | Standard Enter | Message, plural, and translation highlighting |
| INI and packaged data | `.ini`, `.desktop`, `.service`, `.socket`, `.timer`, `.target`, `.mount`, `.path`, corresponding `.in` templates | Standard Enter | Section and key highlighting |
| Make | `Makefile`, `GNUmakefile`, `.mk` | Standard Enter | Target, variable, and comment highlighting |
| CMake | `CMakeLists.txt`, `.cmake` | Standard Enter | Common commands, variables, strings, and comments |

The current header fallback is C++. The next source-tools work covers a
visible mode override, explicit Bash and Lua syntax checks, a selected Python
interpreter and checker, and selected Just recipes. JSON formatting and
diagnostics, CSS loader diagnostics, GLSL compiler diagnostics, and gettext
validation also need IDE operations and their own acceptance evidence.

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
