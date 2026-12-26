#include "assistance.h"

#include "../bridge.h"
#include "editor.h"
#include "positions.h"
#include "textview.h"
#include "tinoxkde.h"

using namespace Qt::StringLiterals;

namespace tkde::editor
{
QString signatureMarkup(const QJsonObject &result)
{
    const auto signatures = result.value(u"signatures"_s).toArray();
    if (signatures.isEmpty()) {
        return {};
    }
    int active = result.value(u"activeSignature"_s).toInt();
    if (active < 0 || active >= signatures.size()) {
        active = 0;
    }
    const auto signature = signatures.at(active).toObject();
    const QString label = signature.value(u"label"_s).toString();
    const auto parameters = signature.value(u"parameters"_s).toArray();
    const int parameter = signature.value(u"activeParameter"_s).toInt(result.value(u"activeParameter"_s).toInt());
    int start = -1, end = -1;
    QJsonObject info;
    if (parameter >= 0 && parameter < parameters.size()) {
        info = parameters.at(parameter).toObject();
        const auto span = info.value(u"label"_s);
        if (span.isArray() && span.toArray().size() == 2) {
            start = span.toArray().at(0).toInt(-1);
            end = span.toArray().at(1).toInt(-1);
        } else if (span.isString() && !span.toString().isEmpty()) {
            // Find repeated parameter labels in their declared order.
            int from = 0;
            for (int i = 0; i <= parameter; ++i) {
                const auto name = parameters.at(i).toObject().value(u"label"_s).toString();
                start = label.indexOf(name, from);
                end = start + name.size();
                if (start < 0) {
                    break;
                }
                from = end;
            }
        }
    }
    QString html = label.toHtmlEscaped();
    if (start >= 0 && end >= start && end <= label.size()) {
        html = label.left(start).toHtmlEscaped() + u"<b>"_s + label.mid(start, end - start).toHtmlEscaped() + u"</b>"_s +
               label.mid(end).toHtmlEscaped();
    }
    return u"<pre>%1</pre>"_s.arg(html) + tdxtext::markup(signature.value(u"documentation"_s)) +
           tdxtext::markup(info.value(u"documentation"_s));
}

namespace
{
constexpr const char *notEnabled = "completion is not enabled for this view (editor.enableCompletion)";

Reply enableCompletion(Bridge &, TextView *view, const QJsonObject &cmd)
{
    QStringList triggers;
    for (const QJsonValue &value : cmd.value("triggers"_L1).toArray()) {
        triggers << value.toString();
    }
    view->setCompletion(true, triggers, cmd.value("minWordLength"_L1).toInt(2));
    return Reply::success();
}

Reply disableCompletion(Bridge &, TextView *view, const QJsonObject &)
{
    view->setCompletion(false);
    return Reply::success();
}

/// The host asks for the list itself (from its own shortcut).
Reply requestCompletion(Bridge &, TextView *view, const QJsonObject &)
{
    if (!view->isCompletionOn()) {
        return Reply::failure(TKDE_E_FAILED, QLatin1String(notEnabled));
    }
    view->text()->run(u"complete"_s);
    return Reply::success();
}

Reply setCompletions(Bridge &, TextView *view, const QJsonObject &cmd)
{
    if (!view->isCompletionOn()) {
        return Reply::failure(TKDE_E_FAILED, QLatin1String(notEnabled));
    }
    QJsonArray items;
    for (const QJsonValue &value : cmd.value("items"_L1).toArray()) {
        QJsonObject item = value.toObject();
        if (!item.value("label"_L1).isString()) {
            return Reply::failure(TKDE_E_INVALID_ARG, u"every completion item needs a string \"label\""_s);
        }
        for (const auto name : {"insertText"_L1, "sortText"_L1, "filterText"_L1}) { // "" stands for the label
            if (item.value(name).toString().isEmpty()) {
                item.remove(name);
            }
        }
        items.append(item);
    }
    const bool accepted = view->setCompletions(cmd.value("req"_L1).toInt(-1), items, cmd.value("isIncomplete"_L1).toBool());
    return Reply::success({{u"stale"_s, !accepted}}); // an answer to an older request is normal, not an error
}

Reply showTooltip(Bridge &, TextView *view, const QJsonObject &cmd)
{
    Position position;
    QString error;
    if (!readPosition(cmd.value("position"_L1), view->document()->buffer(), position, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    const QString markup = cmd.value("markup"_L1).toString();
    // The answer to a hover joins what is known about the diagnostics there.
    const bool shown = view->isVisible() && ((position == view->hoverPosition() && view->text()->showHover(view->hoverRequest(), markup)) ||
                                             view->text()->showTipAt(position, markup));
    return shown ? Reply::success() : Reply::failure(TKDE_E_FAILED, u"that position is not visible in the view"_s);
}

Reply showAssistance(Bridge &, TextView *view, const QJsonObject &cmd)
{
    const Reply stale = Reply::success({{u"stale"_s, true}});
    const bool signature = cmd.value("kind"_L1) == "signatureHelp"_L1;
    const bool hover = cmd.value("kind"_L1) == "hover"_L1;
    if (cmd.contains("version"_L1) && cmd.value("version"_L1).toInteger(-1) != view->document()->version()) {
        return stale;
    }
    if (hover && cmd.value("req"_L1).toInt(-1) != view->hoverRequest()) {
        return stale;
    }
    Position position;
    QString error;
    if (!readPosition(cmd.value("position"_L1), view->document()->buffer(), position, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    const QJsonObject result = cmd.value("result"_L1).toObject();
    if (signature) {
        if (position != view->text()->carets().first().cursor) {
            return stale;
        }
        view->text()->showSignature(signatureMarkup(result));
        return Reply::success();
    }
    const QString markup = tdxtext::markup(result.value("contents"_L1));
    if (hover) {
        view->text()->showHover(view->hoverRequest(), markup);
    } else {
        view->text()->showTipAt(position, markup);
    }
    return Reply::success();
}

// -------------------------------------------------------------------- test hooks

Reply debugAssistanceMarkup(const QJsonObject &cmd)
{
    const QJsonValue result = cmd.value("result"_L1);
    const bool signature = cmd.value("kind"_L1) == "signatureHelp"_L1;
    return Reply::success({{u"markup"_s, signature ? signatureMarkup(result.toObject()) : tdxtext::markup(result)}});
}

/// Takes an item of the last answer, as Return in the list would.
Reply debugAcceptCompletion(Bridge &, TextView *view, const QJsonObject &cmd)
{
    const QString label = view->completionLabels().value(cmd.value("index"_L1).toInt());
    if (!view->text()->acceptCompletion(int(view->text()->completions().indexOf(label)))) {
        return Reply::failure(TKDE_E_FAILED, u"the list does not show this item"_s);
    }
    return Reply::success();
}

Reply debugCompletionState(Bridge &, TextView *view, const QJsonObject &)
{
    if (!view->isCompletionOn()) {
        return Reply::failure(TKDE_E_FAILED, QLatin1String(notEnabled));
    }
    const QStringList labels = view->completionLabels();
    return Reply::success(
        {{u"req"_s, view->completionRequest()}, {u"items"_s, qint64(labels.size())}, {u"labels"_s, QJsonArray::fromStringList(labels)}});
}
} // namespace

void registerAssistanceCommands(Bridge &bridge)
{
    registerCommand(bridge, "editor.enableCompletion", enableCompletion);
    registerCommand(bridge, "editor.disableCompletion", disableCompletion);
    registerCommand(bridge, "editor.requestCompletion", requestCompletion);
    registerCommand(bridge, "editor.setCompletions", setCompletions);
    registerCommand(bridge, "editor.showTooltip", showTooltip);
    registerCommand(bridge, "editor.showAssistance", showAssistance);
    if (bridge.debugCommandsEnabled()) {
        bridge.registerCommand(u"editor.debug.assistanceMarkup"_s, debugAssistanceMarkup);
        registerCommand(bridge, "editor.debug.acceptCompletion", debugAcceptCompletion);
        registerCommand(bridge, "editor.debug.completionState", debugCompletionState);
    }
}
} // namespace tkde::editor
