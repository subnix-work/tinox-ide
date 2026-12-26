// Reading and writing text files so that whatever was not edited stays as it was, byte for byte.
#pragma once

#include "buffer.h"

#include <QJsonObject>

namespace tdxtext
{
/// How text is stored: "utf-8", "utf-8-bom", "utf-16le", "utf-16be" (both also with "-bom"), "iso-8859-1".
struct Format {
    QString encoding = QStringLiteral("utf-8");
    /// "lf", "crlf", "cr", or "mixed": the carriage returns are kept as part of the lines.
    QString lineEnd = QStringLiteral("lf");
};

struct Loaded {
    /// "", or: missing, denied, folder, binary, large, failed
    QString error;
    QString message;
    Buffer text;
    Format format;
    QString realPath;
    /// Changes whenever the file does.
    QString stamp;
    /// Lines indented with a tab, and how often the indentation grows by 2, 4 and 8 spaces.
    QJsonObject indentation;
};

/// Reads a file; what `known` says is not detected. If only its line end is empty, that is still found out.
Loaded load(const QString &path, const Format *known = nullptr);

struct Saved {
    /// "", or: changed (the file is not the one with `stamp`), encoding (a character has no place in it),
    /// owner (replacing it would change its owner), denied, space, failed
    QString error;
    QString message;
    QString realPath;
    QString stamp;
};

/// Replaces a file in one step: a temporary file next to it is written, synchronised and renamed.
/// Permissions, extended attributes and symbolic links are kept. An empty `stamp` replaces anything.
Saved save(const Buffer &text, const QString &path, const Format &format, const QString &stamp, bool secret = false);

/// The stamp of a file now; "" if there is none.
QString stampOf(const QString &path);

/// Encodes one piece of text; false if a character has no place in the encoding.
bool encode(QStringView text, const QString &encoding, QByteArray &out);
} // namespace tdxtext
