# ADR 0006: No KDE Frameworks

Status: accepted. Replaces what is left of the choice of KDE Frameworks in [ADR 0001](0001-architecture.md); the last
step after [ADR 0002](0002-text-component.md), [ADR 0003](0003-menus.md), [ADR 0004](0004-settings.md) and
[ADR 0005](0005-terminal.md).

## Decision

The bridge needs Qt, the C library and libgc. What the last five frameworks and KDE's CMake modules did:

| Before | Now |
|---|---|
| KI18n | gettext of the C library with the same catalogs (`bridge/src/i18n.cpp`); Qt's own texts through `QTranslator` |
| KNotifications (and KConfig through it) | `org.freedesktop.Notifications` on the session bus (`bridge/src/dialog/notify.cpp`) |
| KDBusAddons | a name on the session bus, `org.subnix.tinoxide` (`bridge/src/instance.cpp`) |
| KCoreAddons | the properties of `QApplication` |
| KCrash | nothing: the kernel writes a core dump, which `coredumpctl` lists where systemd collects them |
| extra-cmake-modules | `bridge/cmake/settings.cmake` and `GNUInstallDirs` |

The icon names are those of the freedesktop specification and of Breeze. What the desktop's theme lacks is taken from the
Breeze icons (`breeze-icons`, only pictures), the one thing of KDE a package depends on.

The names `tkde_*`, `libtinoxkde` and the Tinox namespace `tinox.ide.kde` stay: they are the ABI and say nothing to
the user. `core.capabilities` still has the field `kf`, now empty.

## What is better

* The IDE can be installed on any desktop without a part of another one.
* The text of a notification is shown as it is; before, a desktop that reads markup swallowed `List<String>`.
* `core.singleInstance` works. It refused to run in the event loop, but commands run nowhere else.

## What is lost

* The events of the IDE are no longer listed one by one in Plasma's notification settings, only the program.
* DrKonqi does not offer to report a crash.
