#include "class_editor.h"
#include "i18n.h"
#include "theme.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <limits>

namespace {
struct Counts {
    int annotations = 0;
    int pending = 0;
    int excluded = 0;
    int total() const { return annotations + pending + excluded; }
};

struct NamedColor {
    QString name;
    QColor color;
};

void showColor(QAbstractButton *button, const QColor &color, int side)
{
    // An icon rather than a style sheet: per-widget style sheets are slow with many classes.
    button->setIcon(QIcon(colorSwatch(color, side)));
    button->setIconSize(QSize(side, side));
}

QColor mix(const QColor &from, const QColor &to, double share)
{
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * share,
                            from.greenF() + (to.greenF() - from.greenF()) * share,
                            from.blueF() + (to.blueF() - from.blueF()) * share);
}

// A class card with the class color as a strip on the left, as in CVAT. It paints its own frame.
class ClassCard final : public QWidget {
public:
    using QWidget::QWidget;

    void setColor(const QColor &value)
    {
        color = value;
        update();
    }

    void setHighlighted(bool value)
    {
        if (highlighted != value) {
            highlighted = value;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath shape;
        shape.addRoundedRect(frame, 5, 5);
        const auto base = palette().color(QPalette::Base);
        painter.fillPath(shape, base);
        painter.save();
        painter.setClipPath(shape);
        painter.fillRect(QRectF(frame.left(), frame.top(), 7, frame.height()), color);
        painter.restore();
        painter.setPen(QPen(highlighted ? palette().color(QPalette::Highlight)
                                        : mix(base, palette().color(QPalette::Text), 0.22),
                            highlighted ? 1.5 : 1));
        painter.drawPath(shape);
    }

private:
    QColor color;
    bool highlighted = false;
};

bool pickColor(QWidget *owner, QColor &color)
{
    const auto chosen = QColorDialog::getColor(color, owner, tx("Class color"));
    if (!chosen.isValid() || chosen == color)
        return false;
    color = chosen;
    return true;
}

// Name and color of a new class, or a new name for an existing one, as in the CVAT label form.
std::optional<NamedColor> askName(QWidget *parent, const QMap<int, QString> &names, int id, QColor color)
{
    const bool adding = !names.contains(id);
    QDialog dialog(parent);
    dialog.setWindowTitle(adding ? tx("Add Class") : tx("Rename Class"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tx("Class name")));
    auto *row = new QHBoxLayout;
    auto *field = new QLineEdit(names.value(id));
    field->setObjectName("className");
    field->selectAll();
    row->addWidget(field, 1);
    auto *swatch = new QPushButton;
    swatch->setObjectName("classColorPicker");
    swatch->setToolTip(tx("Choose the class color"));
    swatch->setAccessibleName(tx("Class color"));
    swatch->setFixedSize(40, 28);
    swatch->setAutoDefault(false);
    showColor(swatch, color, 18);
    row->addWidget(swatch);
    layout->addLayout(row);
    auto *hint = new QLabel;
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(adding ? tx("Add class") : tx("Save"));
    layout->addWidget(buttons);
    const QColor initial = color;
    const auto validate = [&] {
        const auto name = field->text().trimmed();
        bool duplicate = false;
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            if (it.key() != id && it.value().trimmed().toCaseFolded() == name.toCaseFolded()) {
                duplicate = true;
                break;
            }
        }
        hint->setText(duplicate ? tx("This class name already exists.")
                          : adding ? tx("Use a unique name for this project.")
                                   : tx("All boxes will keep their class ID."));
        ok->setEnabled(!name.isEmpty() && !duplicate && (name != names.value(id) || color != initial));
    };
    QObject::connect(swatch, &QPushButton::clicked, &dialog, [&] {
        if (pickColor(&dialog, color)) {
            showColor(swatch, color, 18);
            validate();
        }
    });
    QObject::connect(field, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    dialog.setMinimumWidth(380);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return NamedColor { field->text().trimmed(), color };
}

int mergeTarget(QWidget *parent, const QMap<int, QString> &names, const QMap<int, QColor> &colors, int source,
                int count)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tx("Merge Classes"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *prompt = new QLabel(tx("Move %1 boxes from “%2” into").arg(count).arg(names.value(source)));
    prompt->setTextFormat(Qt::PlainText);
    prompt->setWordWrap(true);
    layout->addWidget(prompt);
    auto *target = new QComboBox;
    target->setObjectName("mergeTarget");
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (it.key() != source)
            target->addItem(colorSwatch(colors.value(it.key())), QString("%1 · %2").arg(it.key()).arg(it.value()),
                            it.key());
    layout->addWidget(target);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tx("Merge"));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.setMinimumWidth(380);
    return dialog.exec() == QDialog::Accepted ? target->currentData().toInt() : -1;
}
}

std::optional<ClassEdits> editProjectClasses(QWidget *parent, const QMap<int, QString> &original,
                                             const QMap<int, QColor> &colors, qint64 next,
                                             const QVector<Image> &images, int active, bool quickAdd)
{
    ClassEdits edits { original, { }, colors, -1 };
    auto &names = edits.names;
    for (auto it = original.cbegin(); it != original.cend(); ++it)
        if (!edits.colors.value(it.key()).isValid())
            edits.colors.insert(it.key(), defaultClassColor(it.key()));
    const auto originalColors = edits.colors;
    int lastAdded = -1;
    const auto addClass = [&](QWidget *owner) {
        if (next > std::numeric_limits<int>::max()) {
            QMessageBox::information(owner, tx("Add Class"), tx("No more class IDs are available."));
            return -1;
        }
        const int id = int(next);
        const auto choice = askName(owner, names, id, defaultClassColor(id));
        if (!choice)
            return -1;
        ++next;
        names.insert(id, choice->name);
        edits.colors.insert(id, choice->color);
        lastAdded = id;
        return id;
    };
    if (quickAdd) {
        edits.draw = addClass(parent);
        if (edits.draw < 0)
            return std::nullopt;
        return edits;
    }

    QMap<int, Counts> usage;
    for (const auto &image : images) {
        for (const auto &box : image.boxes) {
            if (box.origin == "rejected")
                continue;
            auto &counts = usage[box.category];
            if (image.removed)
                ++counts.excluded;
            else if (box.origin == "pending")
                ++counts.pending;
            else
                ++counts.annotations;
        }
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(tx("Manage Classes"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *top = new QHBoxLayout;
    auto *title = new QLabel(tx("Project classes"));
    auto font = title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.15);
    title->setFont(font);
    top->addWidget(title);
    top->addStretch();
    auto *add = new QPushButton(tx("+ Add class"));
    add->setObjectName("addProjectClass");
    add->setAutoDefault(false);
    top->addWidget(add);
    layout->addLayout(top);

    auto *scroll = new QScrollArea;
    scroll->setObjectName("projectClasses");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *list = new QWidget;
    auto *cards = new QVBoxLayout(list);
    cards->setContentsMargins(0, 0, 4, 0);
    cards->setSpacing(6);
    cards->addStretch();
    scroll->setWidget(list);
    layout->addWidget(scroll, 1);
    auto *hint = new QLabel(tx("Click a color to change it. A class with boxes cannot be deleted: merge it into "
                               "another class to keep its boxes. Changes apply after Save."));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);

    // Cards change one at a time. Rebuilding all of them after every edit took seconds with 1000+ classes.
    struct Card {
        ClassCard *frame;
        QToolButton *swatch;
        QLabel *name;
        QLabel *usage;
        QPushButton *rename;
        QPushButton *merge;
        QPushButton *remove;
    };
    QMap<int, Card> shown;
    int highlighted = -1;
    const auto updateSave = [&] {
        buttons->button(QDialogButtonBox::Save)->setEnabled(names != original || edits.colors != originalColors);
    };
    const auto updateCard = [&](int id) {
        const auto &card = shown[id];
        const auto counts = usage.value(id);
        const auto color = edits.colors.value(id, defaultClassColor(id));
        card.frame->setColor(color);
        card.frame->setProperty("annotations", counts.annotations);
        card.frame->setProperty("pending", counts.pending);
        card.frame->setProperty("excluded", counts.excluded);
        showColor(card.swatch, color, 22);
        card.name->setText(names.value(id));
        auto details = tx("ID %1 · annotations: %2 · pending: %3 · on removed images: %4")
                           .arg(id)
                           .arg(counts.annotations)
                           .arg(counts.pending)
                           .arg(counts.excluded);
        if (!original.contains(id))
            details += " · " + tx("new");
        card.usage->setText(details);
    };
    // Merging and deleting depend on how many classes are left.
    const auto updateButtons = [&] {
        const bool multiple = names.size() > 1;
        for (auto it = shown.cbegin(); it != shown.cend(); ++it) {
            const bool used = usage.value(it.key()).total() > 0;
            it->merge->setEnabled(multiple);
            it->remove->setEnabled(multiple && !used);
            it->remove->setToolTip(!multiple ? tx("A project must keep at least one class.")
                                       : used ? tx("This class is in use. Merge it into another class to keep all its boxes.")
                                              : tx("This class has no boxes and can be deleted."));
        }
    };
    const auto highlight = [&](int id) {
        if (shown.contains(highlighted))
            shown[highlighted].frame->setHighlighted(false);
        highlighted = id;
        if (!shown.contains(id))
            return;
        shown[id].frame->setHighlighted(true);
        const QPointer<QWidget> focused = shown[id].frame;
        QMetaObject::invokeMethod(
            scroll, [scroll, focused] { if (focused) scroll->ensureWidgetVisible(focused); }, Qt::QueuedConnection);
    };
    const auto removeCard = [&](int id) {
        // Hide the card now and delete it later: its own button may be running this.
        const auto card = shown.take(id);
        card.frame->hide();
        card.frame->setObjectName({ });
        cards->removeWidget(card.frame);
        card.frame->deleteLater();
    };
    const auto drop = [&](int id, int target) {
        // Collapse chained merges. Only IDs already stored in the database need moving.
        for (auto it = edits.merges.begin(); it != edits.merges.end();) {
            if (it.value() == id && target < 0) {
                it = edits.merges.erase(it);
                continue;
            }
            if (it.value() == id)
                it.value() = target;
            ++it;
        }
        if (target >= 0) {
            if (original.contains(id))
                edits.merges.insert(id, target);
            auto &dest = usage[target];
            const auto old = usage.value(id);
            dest.annotations += old.annotations;
            dest.pending += old.pending;
            dest.excluded += old.excluded;
        }
        names.remove(id);
        edits.colors.remove(id);
        removeCard(id);
        if (target >= 0)
            updateCard(target);
        updateButtons();
        highlight(target);
        updateSave();
    };
    const auto addCard = [&](int id) {
        auto *frame = new ClassCard(list);
        frame->setObjectName(QString("classCard%1").arg(id));
        frame->setProperty("classId", id);
        auto *row = new QHBoxLayout(frame);
        row->setContentsMargins(14, 7, 8, 7);
        auto *swatch = new QToolButton;
        swatch->setObjectName("classColor");
        swatch->setAutoRaise(true);
        swatch->setFixedSize(30, 30);
        swatch->setToolTip(tx("Change color"));
        swatch->setAccessibleName(tx("Class color"));
        row->addWidget(swatch);
        auto *text = new QVBoxLayout;
        text->setSpacing(1);
        auto *name = new QLabel;
        name->setObjectName("className");
        name->setTextFormat(Qt::PlainText);
        auto bold = name->font();
        bold.setBold(true);
        name->setFont(bold);
        text->addWidget(name);
        auto *usageLabel = new QLabel;
        usageLabel->setObjectName("classUsage");
        usageLabel->setEnabled(false);
        // No word wrap: wrapped labels make every layout pass measure each card's height again.
        usageLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        text->addWidget(usageLabel);
        row->addLayout(text, 1);
        auto *rename = new QPushButton(tx("Rename…"));
        rename->setObjectName("renameClass");
        auto *merge = new QPushButton(tx("Merge into…"));
        merge->setObjectName("mergeClass");
        auto *remove = new QPushButton(tx("Delete"));
        remove->setObjectName("deleteClass");
        for (auto *button : { rename, merge, remove }) {
            button->setAutoDefault(false);
            button->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
            row->addWidget(button);
        }
        QObject::connect(swatch, &QToolButton::clicked, &dialog, [&, id] {
            auto chosen = edits.colors.value(id);
            if (pickColor(&dialog, chosen)) {
                edits.colors[id] = chosen;
                updateCard(id);
                highlight(id);
                updateSave();
            }
        });
        QObject::connect(rename, &QPushButton::clicked, &dialog, [&, id] {
            const auto choice = askName(&dialog, names, id, edits.colors.value(id));
            if (choice) {
                names[id] = choice->name;
                edits.colors[id] = choice->color;
                updateCard(id);
                highlight(id);
                updateSave();
            }
        });
        QObject::connect(merge, &QPushButton::clicked, &dialog, [&, id] {
            const int target = mergeTarget(&dialog, names, edits.colors, id, usage.value(id).total());
            if (target >= 0)
                drop(id, target);
        });
        QObject::connect(remove, &QPushButton::clicked, &dialog, [&, id] { drop(id, -1); });
        // New IDs are always the largest, so appending keeps the cards in ID order.
        cards->insertWidget(cards->count() - 1, frame);
        shown.insert(id, { frame, swatch, name, usageLabel, rename, merge, remove });
        updateCard(id);
    };
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        const int id = addClass(&dialog);
        if (id < 0)
            return;
        addCard(id);
        updateButtons();
        highlight(id);
        updateSave();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QStringList changes;
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            if (!names.contains(it.key())) {
                changes.append(edits.merges.contains(it.key())
                                   ? it.value() + " → " + names.value(edits.merges.value(it.key()))
                                   : tx("Delete “%1”").arg(it.value()));
            }
        }
        if (!changes.isEmpty()) {
            QMessageBox confirm(QMessageBox::Question, tx("Save class changes?"),
                                tx("Merging or deleting classes clears the undo history for this project."),
                                QMessageBox::Save | QMessageBox::Cancel, &dialog);
            confirm.setTextFormat(Qt::PlainText);
            confirm.setInformativeText(changes.join('\n'));
            confirm.setDefaultButton(QMessageBox::Cancel);
            if (confirm.exec() != QMessageBox::Save)
                return;
        }
        if (names.contains(lastAdded))
            edits.draw = lastAdded;
        dialog.accept();
    });
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        addCard(it.key());
    updateButtons();
    highlight(active);
    updateSave();
    dialog.resize(780, 480);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return edits;
}
