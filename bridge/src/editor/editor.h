// The `editor` namespace: documents and views (docs/editor.md) on the text component of the
// Tinox Desktop (bridge/text).
#ifndef TINOXKDE_EDITOR_H
#define TINOXKDE_EDITOR_H

class QJsonObject;

namespace tkde
{
class Bridge;
struct Reply;
namespace editor
{
class TextDocument;
class TextView;

/// Registers every `editor.*` command and adds the namespace to core.capabilities. UI thread.
void registerCommands(Bridge &bridge);

// For the parts of this namespace:
/// What the command's `target` names; null with `fail` set if it is missing, unknown or something else.
TextDocument *documentOf(Bridge &bridge, const QJsonObject &cmd, Reply &fail);
TextView *viewOf(Bridge &bridge, const QJsonObject &cmd, Reply &fail);
/// A command on a document or a view.
void registerCommand(Bridge &bridge, const char *name, Reply (*run)(Bridge &, TextDocument *, const QJsonObject &));
void registerCommand(Bridge &bridge, const char *name, Reply (*run)(Bridge &, TextView *, const QJsonObject &));
} // namespace editor
} // namespace tkde

#endif // TINOXKDE_EDITOR_H
