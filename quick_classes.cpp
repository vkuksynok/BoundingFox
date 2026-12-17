#include "quick_classes.h"
#include "i18n.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>

namespace {
class ClassButton final : public QToolButton {
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent *) override
    {
        // Keep long names from widening the inspector. Preserve the full text for accessibility.
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const int iconSpace = icon().isNull() ? 0 : iconSize().width() + 4;
        option.text = fontMetrics().elidedText(text(), Qt::ElideRight, qMax(0, width() - 16 - iconSpace));
        option.text.replace('&', "&&");
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
    }
};
}

QuickClasses::QuickClasses(QComboBox &classes, QSettings &settings, QAction *customize,
                           const std::function<void(int)> &select)
    : classes(classes)
    , settings(settings)
{
    setObjectName("quickClasses");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *header = new QHBoxLayout;
    title = new QLabel;
    header->addWidget(title);
    header->addStretch();
    edit = new QToolButton;
    edit->setObjectName("editQuickClasses");
    this->customize = customize;
    edit->setDefaultAction(customize);
    edit->setToolButtonStyle(Qt::ToolButtonTextOnly);
    edit->setFocusPolicy(Qt::NoFocus);
    header->addWidget(edit);
    layout->addLayout(header);
    grid = new QGridLayout;
    grid->setSpacing(4);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);

    for (int i = 0; i < limit; ++i) {
        auto *button = new ClassButton(this);
        button->setObjectName(QString("quickClass%1").arg(i + 1));
        button->setFocusPolicy(Qt::NoFocus);
        button->setCheckable(true);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        buttons.append(button);
        auto *shortcut = new QShortcut(QKeySequence(Qt::Key_1 + i), button);
        shortcut->setAutoRepeat(false);
        const auto choose = [this, i, select] {
            if (i < ids.size())
                select(ids[i]);
            updateSelection();
        };
        connect(button, &QToolButton::clicked, this, choose);
        connect(shortcut, &QShortcut::activated, this, choose);
    }
    connect(&classes, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateSelection(); });
    retranslate();
    hide();
}

void QuickClasses::retranslate()
{
    title->setText(tx("Quick classes"));
    customize->setIconText(tx("Edit…"));
    edit->setText(customize->iconText());
    edit->setAccessibleName(tx("Customize quick classes"));
    updateButtons();
}

void QuickClasses::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::LanguageChange)
        retranslate();
}

void QuickClasses::updateSelection()
{
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setChecked(i < ids.size() && classes.currentIndex() >= 0
                               && ids[i] == classes.currentData().toInt());
}

void QuickClasses::save()
{
    QStringList values;
    for (int id : ids)
        values.append(QString::number(id));
    settings.setValue(key, values);
    settings.sync();
}

void QuickClasses::reload(const QString &projectKey, const QMap<int, int> &merges)
{
    key = projectKey + "/quickClasses";
    ids.clear();
    const auto saved = settings.value(key).toStringList();
    for (const auto &value : saved) {
        bool ok;
        const int oldId = value.toInt(&ok);
        const int id = merges.value(oldId, oldId);
        if (ok && classes.findData(id) >= 0 && !ids.contains(id))
            ids.append(id);
        if (ids.size() == limit)
            break;
    }
    if (ids.isEmpty()) {
        if (!saved.isEmpty())
            settings.remove(key);
        for (int i = 0; i < limit && i < classes.count(); ++i)
            ids.append(classes.itemData(i).toInt());
    } else if (ids.size() != saved.size() || !merges.isEmpty()) {
        save();
    }
    updateButtons();
}

void QuickClasses::updateButtons()
{
    for (int i = 0; i < buttons.size(); ++i) {
        auto *button = buttons[i];
        grid->removeWidget(button);
        button->setVisible(i < ids.size());
        if (i >= ids.size())
            continue;
        const auto name = classes.itemText(classes.findData(ids[i]));
        button->setText(QString("%1   %2").arg(i + 1).arg(name));
        button->setIcon(classes.itemIcon(classes.findData(ids[i])));
        button->setShortcut(QKeySequence());
        button->setToolTip(tx("Key %1 · %2 (ID %3)").arg(i + 1).arg(name).arg(ids[i]));
        const bool single = i % 2 == 0 && i + 1 == ids.size();
        grid->addWidget(button, i / 2, i % 2, 1, single ? 2 : 1);
    }
    updateSelection();
    setVisible(!ids.isEmpty());
}

void QuickClasses::configure()
{
    if (ids.isEmpty())
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(tx("Customize Quick Classes"));
    auto *form = new QFormLayout(&dialog);
    auto *count = new QComboBox;
    count->setObjectName("quickClassCount");
    const int maximum = qMin(limit, classes.count());
    for (int i = 1; i <= maximum; ++i)
        count->addItem(QString::number(i), i);
    count->setCurrentIndex(ids.size() - 1);
    form->addRow(tx("Buttons shown"), count);

    QVector<int> order = ids;
    for (int i = 0; order.size() < maximum && i < classes.count(); ++i) {
        const int id = classes.itemData(i).toInt();
        if (!order.contains(id))
            order.append(id);
    }
    QVector<QComboBox *> picks;
    for (int i = 0; i < maximum; ++i) {
        auto *pick = new QComboBox;
        pick->setObjectName(QString("quickClassChoice%1").arg(i + 1));
        pick->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        pick->setMinimumContentsLength(18);
        for (int row = 0; row < classes.count(); ++row) {
            const int id = classes.itemData(row).toInt();
            pick->addItem(classes.itemIcon(row), QString("%1  ·  ID %2").arg(classes.itemText(row)).arg(id), id);
        }
        pick->setCurrentIndex(pick->findData(order[i]));
        pick->setEnabled(i < ids.size());
        picks.append(pick);
        form->addRow(tx("Key %1").arg(i + 1), pick);
        connect(pick, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, [&, i, pick] {
            const int id = pick->currentData().toInt();
            const int other = order.indexOf(id);
            if (other >= 0 && other != i) {
                const QSignalBlocker block(picks[other]);
                order[other] = order[i];
                picks[other]->setCurrentIndex(picks[other]->findData(order[other]));
            }
            order[i] = id;
        });
    }
    connect(count, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, [&](int last) {
        for (int i = 0; i < picks.size(); ++i)
            picks[i]->setEnabled(i <= last);
    });
    auto *hint = new QLabel(tx("Choosing an assigned class swaps the two keys. These shortcuts apply to this project."));
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    dialog.setMinimumWidth(390);
    if (dialog.exec() == QDialog::Accepted) {
        ids = order.mid(0, count->currentData().toInt());
        save();
        updateButtons();
    }
}
