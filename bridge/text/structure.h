// What the brackets and the indentation of a text say about it. Brackets in comments and strings do not count.
#pragma once

#include "document.h"

#include <optional>

namespace tdxtext
{
struct Pair {
    Position open, close;
};

/// Number of blanks and tabs at the beginning.
qsizetype blanks(QStringView line);

/// The bracket after or before a place and its counterpart, at most `reach` lines away.
std::optional<Pair> pairAt(Document &document, Position at, qsizetype reach);
/// The opening bracket that a closing one at this place would belong to.
std::optional<Position> openerOf(Document &document, Position at, QChar close, qsizetype reach);
/// The last opening bracket before `column` that is not closed before it; -1 if there is none.
qsizetype openIn(Document &document, qsizetype line, qsizetype column);

/// Whether lines after this one can be folded into it. Quick; foldEnd() has the last word.
bool canFold(Document &document, qsizetype line, int tabWidth);
/// The last line that would be hidden; `line` itself if there is nothing to fold.
qsizetype foldEnd(Document &document, qsizetype line, int tabWidth);
/// All folds of the text: first line and last hidden one.
QList<QPair<qsizetype, qsizetype>> folds(Document &document, int tabWidth);
} // namespace tdxtext
