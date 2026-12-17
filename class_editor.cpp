#include "class_editor.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <limits>

namespace {
struct Counts {
    int annotations = 0;
    int pending = 0;
    int excluded = 0;
    int total() const { return annotations + pending + excluded; }
};

QString askName(QWidget *parent, const QMap<int, QString> &names, int id = -1)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(id < 0 ? "Add Class" : "Rename Class");
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel("Class name"));
    auto *field = new QLineEdit(names.value(id));
    field->setObjectName("className");
    field->selectAll();
    layout->addWidget(field);
    auto *hint = new QLabel;
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(id < 0 ? "Add class" : "Rename");
    layout->addWidget(buttons);
    const auto validate = [&] {
        const auto name = field->text().trimmed();
        bool duplicate = false;
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            if (it.key() != id && it.value().trimmed().toCaseFolded() == name.toCaseFolded()) {
                duplicate = true;
                break;
            }
        }
        hint->setText(duplicate    ? "This class name already exists."
                          : id < 0 ? "Use a unique name for this project."
                                   : "All boxes will keep their class ID.");
        ok->setEnabled(!name.isEmpty() && !duplicate && name != names.value(id));
    };
    QObject::connect(field, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    dialog.setMinimumWidth(360);
    return dialog.exec() == QDialog::Accepted ? field->text().trimmed() : QString();
}

int mergeTarget(QWidget *parent, const QMap<int, QString> &names, int source, int count)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Merge Classes");
    auto *layout = new QVBoxLayout(&dialog);
    auto *prompt = new QLabel(QString("Move %1 boxes from “%2” into").arg(count).arg(names.value(source)));
    prompt->setTextFormat(Qt::PlainText);
    prompt->setWordWrap(true);
    layout->addWidget(prompt);
    auto *target = new QComboBox;
    target->setObjectName("mergeTarget");
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (it.key() != source)
            target->addItem(QString("%1 · %2").arg(it.key()).arg(it.value()), it.key());
    layout->addWidget(target);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Merge");
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.setMinimumWidth(380);
    return dialog.exec() == QDialog::Accepted ? target->currentData().toInt() : -1;
}
}

std::optional<ClassEdits> editProjectClasses(QWidget *parent, const QMap<int, QString> &original, qint64 next,
                                             const QVector<Image> &images, int active, bool quickAdd)
{
    ClassEdits edits { original, { }, -1 };
    auto &names = edits.names;
    const auto addClass = [&](QWidget *owner) {
        if (next > std::numeric_limits<int>::max()) {
            QMessageBox::information(owner, "Add Class", "No more class IDs are available.");
            return -1;
        }
        const auto name = askName(owner, names);
        if (name.isEmpty())
            return -1;
        const int id = int(next++);
        names.insert(id, name);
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
    dialog.setWindowTitle("Manage Classes");
    auto *layout = new QVBoxLayout(&dialog);
    auto *table = new QTableWidget(0, 5);
    table->setObjectName("projectClasses");
    table->setHorizontalHeaderLabels({ "ID", "Class name", "Annotations", "Pending", "On removed images" });
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    layout->addWidget(table);
    auto *actions = new QHBoxLayout;
    auto *add = new QPushButton("Add…");
    auto *rename = new QPushButton("Rename…");
    auto *merge = new QPushButton("Merge into…");
    auto *remove = new QPushButton("Delete");
    for (auto *button : { add, rename, merge, remove }) {
        actions->addWidget(button);
        button->setAutoDefault(false);
    }
    actions->addStretch();
    layout->addLayout(actions);
    auto *hint = new QLabel;
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);

    const auto selected = [&] {
        const auto *item = table->item(table->currentRow(), 0);
        return item ? item->data(Qt::DisplayRole).toInt() : -1;
    };
    const auto updateActions = [&] {
        const int id = selected();
        const bool multiple = id >= 0 && names.size() > 1;
        const bool used = usage.value(id).total() > 0;
        rename->setEnabled(id >= 0);
        merge->setEnabled(multiple);
        remove->setEnabled(multiple && !used);
        buttons->button(QDialogButtonBox::Save)->setEnabled(names != original);
        hint->setText(!multiple  ? "A project must keep at least one class."
                          : used ? "This class is in use. Merge it into another class to keep all its boxes."
                                 : "This class has no boxes and can be deleted.");
    };
    const auto reload = [&](int id) {
        const QSignalBlocker block(table);
        table->setRowCount(0);
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            const int row = table->rowCount();
            table->insertRow(row);
            const auto counts = usage.value(it.key());
            const QVariantList cells { it.key(), it.value(), counts.annotations, counts.pending, counts.excluded };
            for (int col = 0; col < cells.size(); ++col) {
                auto *item = new QTableWidgetItem;
                item->setData(Qt::DisplayRole, cells[col]);
                table->setItem(row, col, item);
            }
            if (it.key() == id)
                table->setCurrentCell(row, 1);
        }
        if (const auto *item = table->currentItem())
            table->scrollToItem(item);
        updateActions();
    };
    QObject::connect(table, &QTableWidget::currentCellChanged, &dialog, updateActions);
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        const int id = addClass(&dialog);
        if (id >= 0)
            reload(id);
    });
    QObject::connect(rename, &QPushButton::clicked, &dialog, [&] {
        const int id = selected();
        const auto name = askName(&dialog, names, id);
        if (!name.isEmpty()) {
            names[id] = name;
            reload(id);
        }
    });
    QObject::connect(table, &QTableWidget::cellDoubleClicked, rename, &QPushButton::click);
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
        reload(target >= 0 ? target : names.firstKey());
    };
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] { drop(selected(), -1); });
    QObject::connect(merge, &QPushButton::clicked, &dialog, [&] {
        const int id = selected();
        const int target = mergeTarget(&dialog, names, id, usage.value(id).total());
        if (target >= 0)
            drop(id, target);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QStringList changes;
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            if (!names.contains(it.key())) {
                changes.append(edits.merges.contains(it.key())
                                   ? it.value() + " → " + names.value(edits.merges.value(it.key()))
                                   : "Delete “" + it.value() + "”");
            }
        }
        if (!changes.isEmpty()) {
            QMessageBox confirm(QMessageBox::Question, "Save class changes?",
                                "Merging or deleting classes clears the undo history for this project.",
                                QMessageBox::Save | QMessageBox::Cancel, &dialog);
            confirm.setTextFormat(Qt::PlainText);
            confirm.setInformativeText(changes.join('\n'));
            confirm.setDefaultButton(QMessageBox::Cancel);
            if (confirm.exec() != QMessageBox::Save)
                return;
        }
        if (!original.contains(selected()))
            edits.draw = selected();
        dialog.accept();
    });
    reload(active);
    dialog.resize(680, 440);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return edits;
}
