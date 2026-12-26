// Completion lists, snippets and tips; the view draws them itself, so that every application has them.
#pragma once

#include "document.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QQuickPaintedItem>
#include <QTextDocument>

#include <functional>

namespace tdxtext
{
/// What a language server calls MarkupContent or MarkedString, as HTML. HTML in Markdown is not taken over.
QString markup(const QJsonValue &value);

/// A snippet as language servers write them: "for (${1:i}; $2) {\n\t$0\n}".
struct Snippet {
    struct Field { int number; qsizetype start, length; };
    QString text;
    QList<Field> fields; // in the order they are visited; the last one is where the cursor ends

    static Snippet parse(const QString &source);
};

struct Completion {
    QString label, detail, documentation, insert, filter, sort, kind;
    bool snippet = false;
    QJsonObject edit;  // {range, newText}, if the server says what to replace
    QJsonArray others; // edits elsewhere, such as an import

    /// Reads a CompletionItem.
    static Completion read(const QJsonObject &json);
    /// How well it fits to what is typed, 0 being best; -1 if it does not.
    int rank(const QString &typed) const;
};

/// Rich text that loads nothing, whatever it refers to.
class TipDocument : public QTextDocument
{
public:
    using QTextDocument::QTextDocument;

protected:
    QVariant loadResource(int, const QUrl &) override { return {}; }
};

/// A small surface over the text; whoever owns it says what is on it.
class Popup : public QQuickPaintedItem
{
public:
    explicit Popup(QQuickItem *parent);
    std::function<void(QPainter *)> draw;
    std::function<void(QPointF)> clicked;
    std::function<void(int rows)> turned;

    void paint(QPainter *painter) override { draw(painter); }

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    qreal m_turned = 0;
};
} // namespace tdxtext
