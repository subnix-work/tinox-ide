# ADR 0003: Menus, toolbars and shortcuts with Qt instead of KXmlGui

Status: accepted. Replaces the choice of KXmlGui in [ADR 0001](0001-architecture.md); the second step after
[ADR 0002](0002-text-component.md) on the way to an IDE without KDE Frameworks.

## Decision

The `action` namespace is built from `QAction`, `QMenuBar` and `QToolBar`. Three small parts replace what
KConfigWidgets and KXmlGui gave: the table of standard actions, the list of recent files and the shortcut
dialog (`bridge/src/action`). Commands and events stay as they are. Changed shortcuts and recent files keep
the entries KDE wrote, so nothing is lost on an update.

## What is lost

* The standard shortcuts a user changed for all KDE programs are not looked at; those of the IDE are.
* The standard actions `help_about_kde`, `help_donate` and `hamburger_menu`.
* Shortcut schemes, printing and mouse gestures of KDE's dialog, and its toolbar editor.
* In `.rc` files everything but menus, toolbars and actions, such as merging and action lists.

## Still there

KParts, used for the embedded terminal, links KXmlGui itself, so the library goes away only with that step.
