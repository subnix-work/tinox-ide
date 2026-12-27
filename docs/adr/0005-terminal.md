# ADR 0005: The terminal of the Tinox Desktop instead of the Konsole part

Status: accepted. Replaces the choice of Konsole in [ADR 0001](0001-architecture.md); the fourth step after
[ADR 0002](0002-text-component.md), [ADR 0003](0003-menus.md) and [ADR 0004](0004-settings.md) on the way to
an IDE without KDE Frameworks.

## Decision

The terminal is the component `terminal/` of the [Tinox Desktop](https://github.com/subnix-work/tinox-tdx): Qt and
a corrected copy of libvterm (MIT). `bridge/terminal` is a copy of it, taken with `scripts/update-tdx.sh`. The
`terminal` namespace of the bridge keeps its commands and events.

## What is better

* There is always a terminal; nothing has to be installed for it.
* What the shell printed last can still be read when it has ended, and its exit code is known.
* KParts is no longer needed, nor what came with it, among others KXmlGui, KIO and KService. Of KDE Frameworks
  KCoreAddons, KI18n, KCrash, KDBusAddons and KNotifications remain, and KConfig through the last one.

## What is lost

* Konsole's profiles: colours follow the palette, the font is the fixed one of the system.
* Konsole's other functions in its context menu, such as saving the output and changing the encoding.
