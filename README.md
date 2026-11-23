# Plainroot IDE

Plainroot IDE is an agent-assisted development environment for local projects.
It is an optional Plainroot Toolkit consumer in the
[Plainroot Dev Tools workspace](https://github.com/LineageWorks/plainroot-devtools).

The first milestone opens a project folder through the toolkit FileChooser,
browses nested folders with the shared Tree widget, and edits and saves a file.
The IDE owns workspace navigation, Git diff review, and agent sessions.
The standalone `plainroot-editor` supplies the starting point for reusable
editing behavior. See the
[IDE roadmap](https://github.com/LineageWorks/plainroot-docs/blob/main/plainroot-ide-roadmap.md).

## Configure

Run `meson setup build` with `plainroot-toolkit` available through `pkg-config`.
The initial checkout contains the Meson project and dependency check.

## License

GNU General Public License version 3 or later. See [LICENSE](LICENSE).
