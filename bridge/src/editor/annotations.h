// What the logic knows about a text: diagnostics, semantic colours, breakpoints, the stop line.
// The document's Notes keep all of it with the text while that is edited.
#ifndef TINOXKDE_EDITOR_ANNOTATIONS_H
#define TINOXKDE_EDITOR_ANNOTATIONS_H

namespace tkde
{
class Bridge;
namespace editor
{
void registerAnnotationCommands(Bridge &bridge);
} // namespace editor
} // namespace tkde

#endif // TINOXKDE_EDITOR_ANNOTATIONS_H
