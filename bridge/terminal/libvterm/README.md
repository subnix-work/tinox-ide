# libvterm

[libvterm](https://www.leonerd.org.uk/code/libvterm/) 0.3.3 by Paul Evans, MIT licence (`LICENSE`), used by the terminal.

This is a copy because 0.3.3 writes outside of its memory or ends the program for some output, for example a binary file
printed by accident or what a remote computer sends. Found with random input and AddressSanitizer. The changes are marked
with `TDX:` in the source, `tdx.patch` has them all:

- a remembered cursor position (`ESC 8`) is limited to the screen, which may have become smaller
- a scrolling region of which nothing is left after a change of the size is given up; empty regions are not scrolled
- repeating a character (`CSI b`) neither runs forever without one nor past the end of the line
- control characters that arrive as UTF-8 no longer move the cursor out of the line
- a left margin at the right edge is refused
- wide characters at the edge do not write behind the line
- losing the cursor during a change of the size does not end the program

`src/` and `include/` are otherwise unchanged; programs and tests of the original are left out.
