# Changelog

## 0.1.8

The IDE no longer needs KDE Frameworks, KTextEditor or Konsole, only Qt 6 (docs/adr/0006-without-kde.md). The editor and the
terminal are the components of the Tinox Desktop; settings, shortcuts, menus, notifications, translations and the single
instance are its own. Settings stay in the same file (`tinoxiderc`).

New: right click on a tab closes the others, those to the right or left, or the unmodified ones.

Packages: drop the KDE dependencies; needed are `qt6-base`, `qt6-declarative`, `breeze-icons` and `gc`.

## 0.1.7

Built with Tinox 2.9.11: the manifest, the manual's example and the test fixtures name compiler 2.9.11, the `tinox.core.json` dependency is 1.1.13, the Flatpak builds the 2.9.11 toolchain, and the environment check and the documentation require Tinox 2.9.11. No functional changes.

## 0.1.6

Built with Tinox 2.9.10: the manifest, the manual's example and the test fixtures name compiler 2.9.10, the `tinox.core.json` dependency is 1.1.12, the Flatpak builds the 2.9.10 toolchain, and the environment check and the documentation require Tinox 2.9.10. No functional changes.

## 0.1.5

Built with Tinox 2.9.9: the manifest, the manual's example and the fixtures of the tests that build real projects name
compiler 2.9.9, the `tinox.core.json` dependency is 1.1.11, the Flatpak builds the 2.9.9 toolchain, and the environment check and
the documentation require Tinox 2.9.9. The Tinox garbage collector is now the compiler default. No functional changes.

## 0.1.4

Fixes the build with Tinox 2.9.8: its compiler now enforces complexity limits by default, and 24 functions of the IDE exceed
them, so 0.1.3 did not build. `tinox.toml` sets `[analysis] level = "warn"` (the functions are reported as warnings) until they are
split up. No functional changes. 0.1.3 is superseded.

## 0.1.3

Built with Tinox 2.9.8: the manifest, the manual's example and the fixtures of the tests that build real projects name
compiler 2.9.8, the `tinox.core.json` dependency is 1.1.10, and the environment check and the documentation require Tinox 2.9.8.
No functional changes.

## 0.1.2

Built with Tinox 2.9.7: the manifest, the manual's example and the fixtures of the tests that build real projects name
compiler 2.9.7, the `tinox.core.json` dependency is 1.1.9, and the environment check and the documentation require Tinox 2.9.7.
No functional changes.

## 0.1.1

Built with Tinox 2.9.6: the manifest, the manual's example and the fixtures of the tests that build real projects name
compiler 2.9.6 (the compiler rejects a `tinox.toml` that asks for another version), the `tinox.core.json` dependency is
1.1.8, and the environment check and the documentation require Tinox 2.9.6. No functional changes.

## 0.1.0 (development)

Initial development version: KDE editor, project tree, LSP diagnostics and navigation,
formatting, semantic highlighting, search, terminal, build/run/test integration.
Desktop/MIME integration, staged installation, Arch VCS package and Flatpak packaging.
Debugger integration (issue #31): gutter breakpoints, run to cursor, step over/in/out, continue, variables, call stack,
threads and a debug console through the Debug Adapter Protocol (`tinox dap`).
Accessibility (issue #32): accessible names on all focusable widgets with an automated audit, focus commands for the
project tree, bottom panel and editor, a Debug menu, legible log colours on dark and high-contrast schemes.
File-scoped test discovery (issue #63): Discover Tests in Current File, a scope label above the test tree, and a cancelled
discovery no longer replaces earlier results.
Localisation (issue #32): the bridge translates the UI strings it is given (KDE catalogs, domain tinox-ide), `Tr` for messages
assembled at run time, `scripts/i18n-extract.py` and a German translation.
