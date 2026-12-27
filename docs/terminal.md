# Embedded terminal

Issue #14. Open the Terminal tab in the bottom dock with **F4** or
**View → Open Terminal**. The shell starts lazily in the current project root,
otherwise in the home directory. Opening or closing a project changes its
working directory. If a foreground program is running, the directory stays
unchanged and a message explains why; input is never sent to that program.
Opening the terminal after the shell exits starts a new session.

The terminal is that of the Tinox Desktop ([ADR 0005](adr/0005-terminal.md)). `bridge/terminal` is a copy: change
it in tinox-tdx, then run `scripts/update-tdx.sh`. It runs the shell in `$SHELL` and is an `xterm-256color` with
true colour, 10,000 lines of history and mouse support. The context menu, the search bar and the questions
belong to the IDE (`bridge/src/terminal`).

| Keys | |
|---|---|
| Ctrl+Shift+C, Ctrl+Shift+V, Ctrl+Shift+A | copy, paste, select all; also Ctrl+Insert, Shift+Insert |
| Ctrl+Shift+F | search; Enter goes up, Shift+Enter down, Esc closes |
| Ctrl+Shift+K | clear |
| Ctrl++, Ctrl+-, Ctrl+0, Ctrl+wheel | size of the letters |
| Shift+Page Up, Shift+Page Down, Ctrl+Shift+Up, Ctrl+Shift+Down | scroll |
| Menu, Shift+F10 | context menu |
| Ctrl+click | opens a web address |

A shell gets all other keys that terminals know, also those the IDE has a shortcut for, such as Ctrl+R. Function keys,
Ctrl+Alt, Ctrl+Tab, Ctrl+Page Up and Down and the other combinations with Ctrl+Shift stay with the IDE; programs that use
the whole screen, such as `htop`, get the function keys, too. Pasting several lines asks first if the program would run
them at once. Dropped files become quoted paths.

If the shell cannot be started, a read-only `QPlainTextEdit`
console is embedded instead. It accepts output through `sendText`, with
incremental ANSI SGR decoding (normal/bright foreground/background colours,
bold and reset); it does not execute commands or emulate cursor controls.
History is limited to 10,000 blocks. Unsupported CSI sequences are discarded.

## Bridge commands

All commands execute on Qt's main thread. IDs belong to stable container
widgets, usable with `Embed` and released with `core.release` / `tkde_release`.
The C ABI is unchanged; `core.capabilities` advertises `terminal`.

| Command | Fields | Reply |
|---|---|---|
| `terminal.create` | `directory` (existing absolute path, default home), `title` (default Terminal), `backend` (`auto` or `console`, default auto), `command` (array: program and arguments, default the user's shell) | `id`, `backend` (`terminal` or `console`), `reason` (why the program could not be started, if so) |
| `terminal.sendText` | `target`, `text` | Standard reply; shell input or console output |
| `terminal.setTitle` | `target`, `title` | Standard reply |
| `terminal.setDirectory` | `target`, `directory` | Standard reply; refuses a busy shell and invalid directories |
| `terminal.info` | `target` | `backend`, `directory` (last requested directory), `title`, `finished` |

When the program ends, the bridge emits `terminal.finished {code}` with its container `target`; `code` is the
exit code, or 128 and the number of the signal. The container survives with the last output, so
window redraws keep valid embed IDs. Explicit release and application shutdown
do not emit this event; the program gets a SIGHUP, as when a real terminal is closed.

`tinox.ide.ui.Terminal` wraps these commands and routes `onFinished` events.
`tinox.ide.terminal.TerminalPanel` installs the IDE tab, command and workspace
subscriptions. The title API sets the embedded widget title; the tab remains
labelled Terminal.

## Tests

`make test-bridge` runs a real shell: directory, busy programs, pasting, menu, search, exit code and release;
and the console with ANSI sequences split across writes. Tinox mock tests cover the
typed wrapper, lazy startup, workspace changes, busy errors and session restart. The terminal itself is tested in
tinox-tdx (`terminal/tests`, `scripts/smoke-terminal*.sh`).
