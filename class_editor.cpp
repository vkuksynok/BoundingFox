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

void paintColorButton(QAbstractButton *button, const QColor &color)
{
    button->setStyleSheet(QString("QAbstractButton { background: %1; border: 1px solid %2; border-radius: 5px; }"
                                  "QAbstractButton:hover { border: 2px solid palette(highlight); }")
                              .arg(color.name(), color.darker(150).name()));
}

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
    swatch->setFixedSize(34, 26);
    swatch->setAutoDefault(false);
    paintColorButton(swatch, color);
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
            paintColorButton(swatch, color);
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

    QVector<QWidget *> shown;
    std::function<void(int)> reload;
    const auto updateSave = [&] {
        buttons->button(QDialogButtonBox::Save)->setEnabled(names != original || edits.colors != originalColors);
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
        reload(target >= 0 ? target : -1);
    };
    reload = [&](int focus) {
        // Hide replaced cards now and delete them later: a card's own button may be running this.
        for (auto *card : shown) {
            card->hide();
            card->setObjectName({ });
            cards->removeWidget(card);
            card->deleteLater();
        }
        shown.clear();
        QWidget *focused = nullptr;
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            const int id = it.key();
            const auto counts = usage.value(id);
            const auto color = edits.colors.value(id, defaultClassColor(id));
            auto *card = new QFrame(list);
            card->setObjectName(QString("classCard%1").arg(id));
            card->setProperty("classId", id);
            card->setProperty("annotations", counts.annotations);
            card->setProperty("pending", counts.pending);
            card->setProperty("excluded", counts.excluded);
            const bool highlighted = id == active || id == focus;
            // The button rule keeps native padding, which a parent style sheet otherwise drops.
            card->setStyleSheet(QString("#%1 { background: palette(base); border: 1px solid %2; border-left: 7px solid %3;"
                                        " border-radius: 5px; } #%1 QPushButton { padding: 4px 10px; }")
                                    .arg(card->objectName(), highlighted ? "palette(highlight)" : "palette(mid)",
                                         color.name()));
            auto *row = new QHBoxLayout(card);
            row->setContentsMargins(10, 7, 8, 7);
            auto *swatch = new QToolButton;
            swatch->setObjectName("classColor");
            swatch->setFixedSize(28, 28);
            swatch->setToolTip(tx("Change color"));
            swatch->setAccessibleName(tx("Class color"));
            paintColorButton(swatch, color);
            row->addWidget(swatch);
            auto *text = new QVBoxLayout;
            text->setSpacing(1);
            auto *name = new QLabel(it.value());
            name->setObjectName("className");
            name->setTextFormat(Qt::PlainText);
            auto bold = name->font();
            bold.setBold(true);
            name->setFont(bold);
            text->addWidget(name);
            auto details = tx("ID %1 · annotations: %2 · pending: %3 · on removed images: %4")
                               .arg(id)
                               .arg(counts.annotations)
                               .arg(counts.pending)
                               .arg(counts.excluded);
            if (!original.contains(id))
                details += " · " + tx("new");
            auto *usageLabel = new QLabel(details);
            usageLabel->setObjectName("classUsage");
            usageLabel->setEnabled(false);
            usageLabel->setWordWrap(true);
            text->addWidget(usageLabel);
            row->addLayout(text, 1);
            auto *rename = new QPushButton(tx("Rename…"));
            rename->setObjectName("renameClass");
            auto *merge = new QPushButton(tx("Merge into…"));
            merge->setObjectName("mergeClass");
            auto *remove = new QPushButton(tx("Delete"));
            remove->setObjectName("deleteClass");
            const bool multiple = names.size() > 1;
            merge->setEnabled(multiple);
            remove->setEnabled(multiple && !counts.total());
            remove->setToolTip(!multiple        ? tx("A project must keep at least one class.")
                                   : counts.total() ? tx("This class is in use. Merge it into another class to keep all its boxes.")
                                                    : tx("This class has no boxes and can be deleted."));
            for (auto *button : { rename, merge, remove }) {
                button->setAutoDefault(false);
                button->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
                row->addWidget(button);
            }
            QObject::connect(swatch, &QToolButton::clicked, &dialog, [&, id] {
                auto chosen = edits.colors.value(id);
                if (pickColor(&dialog, chosen)) {
                    edits.colors[id] = chosen;
                    reload(id);
                }
            });
            QObject::connect(rename, &QPushButton::clicked, &dialog, [&, id] {
                const auto choice = askName(&dialog, names, id, edits.colors.value(id));
                if (choice) {
                    names[id] = choice->name;
                    edits.colors[id] = choice->color;
                    reload(id);
                }
            });
            QObject::connect(merge, &QPushButton::clicked, &dialog, [&, id] {
                const int target = mergeTarget(&dialog, names, edits.colors, id, usage.value(id).total());
                if (target >= 0)
                    drop(id, target);
            });
            QObject::connect(remove, &QPushButton::clicked, &dialog, [&, id] { drop(id, -1); });
            cards->insertWidget(cards->count() - 1, card);
            shown.append(card);
            if (highlighted && (id == focus || !focused))
                focused = card;
        }
        if (focused)
            QMetaObject::invokeMethod(scroll, [scroll, focused] { scroll->ensureWidgetVisible(focused); },
                                      Qt::QueuedConnection);
        updateSave();
    };
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        const int id = addClass(&dialog);
        if (id >= 0)
            reload(id);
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
    reload(-1);
    dialog.resize(780, 480);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return edits;
}
