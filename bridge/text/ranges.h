// Pieces of a text that follow what is typed around them: folds, diagnostics, colours, hints.
#pragma once

#include "buffer.h"

#include <QList>

namespace tdxtext
{
struct Range {
    Position from, to;
    int value = 0; // what it means to its owner

    /// To be told about every edit (Document::edited). What is typed at either end does not belong to the range,
    /// unless it `grows`.
    void follow(Position start, Position stop, Position end, bool grows = false)
    {
        if (to < start) {
            return;
        }
        const bool had = from < to;
        from = moved(from, start, stop, end, grows);
        to = moved(to, start, stop, end, !grows);
        if (to <= from) {
            to = from;
            value = had ? gone : value;
        }
    }
    /// Its text was removed.
    bool isGone() const { return value == gone; }

    static constexpr int gone = -2147483647 - 1;
};

class Ranges
{
public:
    QList<Range> all;

    /// Ranges whose text is gone are removed if `drop` is set.
    void edited(Position from, Position to, Position end, bool drop)
    {
        for (Range &range : all) {
            const int value = range.value;
            range.follow(from, to, end);
            range.value = drop ? range.value : value;
        }
        if (drop) {
            all.removeIf([](const Range &range) { return range.isGone(); });
        }
    }
};
} // namespace tdxtext
