#include "options.h"

#include "../config/file.h"
#include "textview.h"

#include <KLocalizedString>

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFormLayout>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
config::Group group()
{
    return config::File::open()->group(u"Text View"_s);
}
} // namespace

int Options::standardFontSize()
{
    return QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont)).pixelSize();
}

Options &Options::current()
{
    static Options options = [] {
        const Options standard;
        const config::Group from = group();
        return Options{.fontSize = from.read(u"fontSize"_s, 0),
                       .wrap = from.read(u"wrap"_s, standard.wrap),
                       .lineNumbers = from.read(u"lineNumbers"_s, standard.lineNumbers),
                       .folding = from.read(u"folding"_s, standard.folding),
                       .closeBrackets = from.read(u"closeBrackets"_s, standard.closeBrackets),
                       .useSpaces = from.read(u"useSpaces"_s, standard.useSpaces),
                       .tabWidth = qBound(1, from.read(u"tabWidth"_s, standard.tabWidth), 16)};
    }();
    return options;
}

void Options::write() const
{
    const config::File::Ptr file = config::File::open();
    config::Group to = file->group(u"Text View"_s);
    to.write(u"fontSize"_s, fontSize);
    to.write(u"wrap"_s, wrap);
    to.write(u"lineNumbers"_s, lineNumbers);
    to.write(u"folding"_s, folding);
    to.write(u"closeBrackets"_s, closeBrackets);
    to.write(u"useSpaces"_s, useSpaces);
    to.write(u"tabWidth"_s, tabWidth);
    file->sync();
    const QWidgetList all = QApplication::allWidgets();
    for (QWidget *widget : all) {
        if (auto *view = qobject_cast<TextView *>(widget)) {
            view->applyOptions();
        }
    }
}

void Options::configure(QWidget *parent)
{
    auto *dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(u"editorOptions"_s);
    dialog->setWindowTitle(i18n("Configure Editor"));
    const Options now = current();
    auto *form = new QFormLayout(dialog);

    auto *size = new QSpinBox;
    size->setRange(5, 72);
    size->setSpecialValueText(i18nc("font size", "As in the system"));
    size->setSuffix(i18nc("pixels, after a number", " px"));
    size->setValue(now.fontSize == 0 ? 5 : now.fontSize);
    form->addRow(i18n("&Font size:"), size);
    auto *width = new QSpinBox;
    width->setRange(1, 16);
    width->setValue(now.tabWidth);
    form->addRow(i18n("&Indentation width:"), width);
    const auto box = [form](const QString &text, bool on) {
        auto *out = new QCheckBox(text);
        out->setChecked(on);
        form->addRow(out);
        return out;
    };
    auto *spaces = box(i18n("Indent with &spaces instead of tabs"), now.useSpaces);
    auto *wrap = box(i18n("&Wrap long lines"), now.wrap);
    auto *numbers = box(i18n("Show line &numbers"), now.lineNumbers);
    auto *folding = box(i18n("Lines can be f&olded"), now.folding);
    auto *brackets = box(i18n("Close &brackets and quotes while typing"), now.closeBrackets);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(dialog, &QDialog::accepted, dialog, [=] {
        current() = Options{.fontSize = size->value() == size->minimum() ? 0 : size->value(),
                            .wrap = wrap->isChecked(),
                            .lineNumbers = numbers->isChecked(),
                            .folding = folding->isChecked(),
                            .closeBrackets = brackets->isChecked(),
                            .useSpaces = spaces->isChecked(),
                            .tabWidth = width->value()};
        current().write();
    });
    dialog->open();
}
} // namespace tkde::editor
