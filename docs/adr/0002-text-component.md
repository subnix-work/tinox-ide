# ADR 0002: The text component of the Tinox Desktop instead of KTextEditor

Status: accepted. Replaces the choice of KTextEditor and KSyntaxHighlighting in
[ADR 0001](0001-architecture.md); everything else there still holds.

## Decision

The editor is the text component of the [Tinox Desktop](https://github.com/subnix-work/tinox-tdx)
(`text/`, Qt only). `bridge/text` is a copy of it, taken with `scripts/update-text.sh`, so that the
IDE builds offline and from a release archive. The `editor` namespace of the bridge keeps its
commands and events; the Tinox side did not change.

## Reasons

* The IDE is to run in the Tinox Desktop without KDE Frameworks. The editor was the first and
  largest dependency; menus, settings and the terminal follow one by one.
* The desktop's editor and the IDE share one implementation, one look and one set of languages.

## What is lost

* Remote files (KIO), Vi mode, spell checking, printing, scripts, document variables and `.editorconfig`.
* Encodings other than UTF-8, UTF-16 and ISO-8859-1.
* Most of the colour themes and languages: four themes and the languages in `bridge/text/syntax` remain.
* Undo across reading a file again.
