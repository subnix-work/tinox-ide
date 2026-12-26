// How texts are shown and edited: one set of options for all views, kept in the group "Text View"
// of the application's configuration.
#ifndef TINOXKDE_EDITOR_OPTIONS_H
#define TINOXKDE_EDITOR_OPTIONS_H

class QWidget;

namespace tkde::editor
{
struct Options {
    int fontSize = 0; // in pixels
    bool wrap = true;
    bool lineNumbers = true;
    bool folding = true;
    bool closeBrackets = false;
    bool useSpaces = true; // unless the file is indented with tabs
    int tabWidth = 4;      // unless the file tells

    /// Read once.
    static Options &current();
    static int standardFontSize();
    void write() const;
    /// Shows the dialog; every view follows when it is accepted.
    static void configure(QWidget *parent);
};
} // namespace tkde::editor

#endif // TINOXKDE_EDITOR_OPTIONS_H
