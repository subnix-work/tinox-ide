# ADR 0004: Settings files and dialogs with Qt instead of KConfig

Status: accepted. Replaces the choice of KConfig in [ADR 0001](0001-architecture.md); the third step after
[ADR 0002](0002-text-component.md) and [ADR 0003](0003-menus.md) on the way to an IDE without KDE Frameworks.

## Decision

`config::File` (`bridge/src/config`) reads and writes the settings. It keeps KConfig's file, place and
format, so `~/.config/tinoxiderc` stays valid in both directions: an older version of the IDE can read what this
one writes. `QSettings` was no choice: it escapes values and nests groups in its own way.

"Do not ask again" and the settings dialog built from a description use Qt widgets instead of KMessageBox and
KPageDialog.

## What is lost

* System-wide defaults: only the user's file is read, not files of the same name in `XDG_CONFIG_DIRS`, nor
  `kdeglobals`.
* Entries an administrator locked (`[$i]`) and commands in values (`$(...)`).

## What is better

* Comments and the order of the lines stay.
* `config.watch` sees every change of the file, not only those announced over D-Bus.

## Still there

KNotifications, KParts and KDBusService use KConfig themselves. It goes away with them.
