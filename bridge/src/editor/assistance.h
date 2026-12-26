// Completion, hover and signature help: the view asks with an event, the logic (the language
// server) answers later, and an answer that comes too late is ignored.
#ifndef TINOXKDE_EDITOR_ASSISTANCE_H
#define TINOXKDE_EDITOR_ASSISTANCE_H

class QJsonObject;
class QString;

namespace tkde
{
class Bridge;
namespace editor
{
/// Renders signature help with its active parameter emphasized.
QString signatureMarkup(const QJsonObject &result);

void registerAssistanceCommands(Bridge &bridge);
} // namespace editor
} // namespace tkde

#endif // TINOXKDE_EDITOR_ASSISTANCE_H
