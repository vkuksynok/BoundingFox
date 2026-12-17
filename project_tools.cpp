#include "project_tools.h"
#include "i18n.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>

std::optional<ExportRequest> chooseExport(QWidget *owner, const Dataset &project, const QString &python)
{
    QDialog dialog(owner);
    dialog.setWindowTitle(tx("Export YOLO dataset"));
    auto *form = new QFormLayout(&dialog);
    auto *dest = new QLineEdit;
    dest->setPlaceholderText(tx("Path to a new folder"));
    auto *path = new QHBoxLayout;
    path->addWidget(dest);
    auto *browse = new QPushButton(tx("Browse…"));
    path->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto dir = QFileDialog::getExistingDirectory(&dialog, tx("Parent folder"));
        if (!dir.isEmpty())
            dest->setText(QDir(dir).filePath("BoundingFox-export"));
    });
    form->addRow(tx("Destination"), path);
    auto *review = new QCheckBox(tx("Only frames marked reviewed or empty"));
    auto *conflicts = new QCheckBox(tx("Hold back empty labels with pending detections"));
    auto *training = new QCheckBox(tx("Require train and validation sets with no identical files across splits"));
    auto *verify = new QCheckBox(tx("Verify with the Ultralytics training loader before publishing"));
    auto *interpreter = new QLineEdit(python);
    interpreter->setPlaceholderText(tx("Python executable with Ultralytics"));
    interpreter->setVisible(false);
    auto *remap = new QCheckBox(tx("Renumber class IDs in this export only"));
    conflicts->setChecked(true);
    form->addRow(review);
    form->addRow(conflicts);
    form->addRow(training);
    form->addRow(verify);
    form->addRow(interpreter);
    form->addRow(remap);
    auto *val = new QSpinBox(&dialog);
    auto *test = new QSpinBox(&dialog);
    const auto sources = project.videos();
    const bool video = !sources.isEmpty();
    auto *byVideo = new QCheckBox(tx("Keep each video in a single split"), &dialog);
    auto *splitHint = new QLabel(&dialog);
    byVideo->setVisible(sources.size() > 1);
    splitHint->setVisible(video);
    if (video) {
        auto *split = new QHBoxLayout;
        for (auto *spin : { val, test }) {
            spin->setRange(0, 99);
            spin->setSuffix("%");
            split->addWidget(new QLabel(spin == val ? tx("Validation") : tx("Test")));
            split->addWidget(spin);
        }
        form->addRow(tx("Video frames"), split);
        if (sources.size() > 1)
            form->addRow(byVideo);
        ExportOptions suggested;
        suggested.validation = 20;
        if (project.plan(suggested).errors.isEmpty())
            val->setValue(20);
        form->addRow(splitHint);
    } else {
        val->hide();
        test->hide();
    }
    auto *summary = new QPlainTextEdit;
    summary->setReadOnly(true);
    form->addRow(summary);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tx("Export"));
    form->addRow(buttons);
    ExportRequest result;
    bool valid = false;
    const auto enable = [&] {
        result.destination = dest->text().trimmed();
        result.options.verifyPython = verify->isChecked() ? interpreter->text().trimmed() : QString();
        buttons->button(QDialogButtonBox::Ok)
            ->setEnabled(valid && !result.destination.isEmpty()
                         && (!verify->isChecked() || !result.options.verifyPython.isEmpty()));
    };
    const auto update = [&] {
        interpreter->setVisible(verify->isChecked());
        training->setEnabled(!verify->isChecked());
        result.options = { review->isChecked(),    training->isChecked() || verify->isChecked(),
                           conflicts->isChecked(), remap->isChecked(),
                           val->value(),           test->value() };
        result.options.splitByVideo = byVideo->isChecked();
        splitHint->setText(byVideo->isChecked()
                               ? tx("Shares use whole labeled videos in import order.")
                               : tx("Shares use labeled scenes in timeline order. The rest go to training."));
        try {
            const auto plan = project.plan(result.options);
            summary->setPlainText(plan.summary());
            valid = plan.errors.isEmpty();
        } catch (const std::exception &error) {
            summary->setPlainText(QString::fromUtf8(error.what()));
            valid = false;
        }
        enable();
    };
    for (auto *box : { review, training, conflicts, remap, verify, byVideo })
        QObject::connect(box, &QCheckBox::toggled, &dialog, update);
    for (auto *spin : { val, test })
        QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), &dialog, update);
    QObject::connect(dest, &QLineEdit::textChanged, &dialog, enable);
    QObject::connect(interpreter, &QLineEdit::textChanged, &dialog, enable);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    dialog.resize(600, 520);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return result;
}

void showStatistics(QWidget *owner, const Dataset &project, const QVector<Image> &images)
{
    QDialog dialog(owner);
    dialog.setWindowTitle(tx("Dataset overview"));
    auto *layout = new QVBoxLayout(&dialog);
    const auto names = project.classes();
    QMap<int, int> annotations, pending, manual;
    QMap<int, QSet<int>> frames;
    QSet<QPair<int, int>> scenes;
    int active = 0, reviewed = 0, failures = 0, noBoxes = 0, unprocessed = 0, issues = 0;
    for (const auto &image : images) {
        if (image.removed)
            continue;
        ++active;
        reviewed += image.reviewed;
        failures += image.inference == "error";
        noBoxes += image.inference == "none";
        unprocessed += image.inference.isEmpty();
        issues += !image.issues.isEmpty();
        if (image.scene)
            scenes.insert(image.sceneKey());
        for (const auto &box : image.boxes) {
            if (box.origin == "pending")
                ++pending[box.category];
            if (box.suggestionOnly())
                continue;
            ++annotations[box.category];
            manual[box.category] += box.origin == "manual";
            frames[box.category].insert(image.id);
        }
    }
    layout->addWidget(
        new QLabel(tx("%1 images   ·   %2 scenes   ·   %3 reviewed   ·   %4 with label issues   ·   %8 videos\n"
                           "%5 not run   ·   %6 without matching detections   ·   %7 inference errors")
                       .arg(active)
                       .arg(scenes.size())
                       .arg(reviewed)
                       .arg(issues)
                       .arg(unprocessed)
                       .arg(noBoxes)
                       .arg(failures)
                       .arg(project.videos().size())));
    auto *table = new QTableWidget(names.size(), 5);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setHorizontalHeaderLabels({ tx("Class"), tx("Images"), tx("Annotations"), tx("Manual"), tx("Pending") });
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    int row = 0;
    for (auto it = names.cbegin(); it != names.cend(); ++it, ++row) {
        const int id = it.key();
        table->setItem(row, 0, new QTableWidgetItem(QString("%1 · %2").arg(id).arg(it.value())));
        int column = 1;
        for (int value : QVector<int> { int(frames.value(id).size()), annotations.value(id), manual.value(id),
                                        pending.value(id) }) {
            auto *item = new QTableWidgetItem;
            item->setData(Qt::DisplayRole, value);
            table->setItem(row, column++, item);
        }
    }
    table->setSortingEnabled(true);
    layout->addWidget(table, 2);
    auto *details = new QPlainTextEdit;
    details->setReadOnly(true);
    details->setPlainText(project.plan().summary() + "\n\n" + project.notices().join('\n'));
    layout->addWidget(details, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(740, 560);
    dialog.exec();
}

DuplicateReport findDuplicates(const QVector<Image> &images, const Dataset::Progress &progress)
{
    // Five disjoint bands ensure hashes differing in up to four bits share a bucket.
    struct Sample {
        int row;
        quint64 hash;
        QColor color;
    };
    QHash<quint32, QVector<Sample>> buckets;
    QHash<QByteArray, int> exact;
    DuplicateReport report;
    const auto match = [&](int row, int other, bool identical) {
        report.ids.insert(images[row].id);
        report.ids.insert(images[other].id);
        if (identical)
            ++report.exact;
        else
            ++report.similar;
        if (report.examples.size() < 12)
            report.examples.append((identical ? tx("Identical · ") : tx("Similar · ")) + images[other].relative + "  /  "
                                   + images[row].relative);
    };
    for (int i = 0; i < images.size(); ++i) {
        const auto &image = images[i];
        if (image.removed)
            continue;
        if (!progress(i, TX_NOOP("Comparing images")))
            return { };
        const auto pixels = checkedImage(image);
        if (exact.contains(image.digest)) {
            match(i, exact.value(image.digest), true);
            continue;
        }
        exact.insert(image.digest, i);
        const auto thumb = pixels.scaled(9, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        const auto color = thumb.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0);
        quint64 hash = 0;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                hash = (hash << 1) | (qGray(thumb.pixel(x, y)) < qGray(thumb.pixel(x + 1, y)));
        int other = -1;
        for (int band = 0; band < 5 && other < 0; ++band) {
            const quint32 key = (band << 13) | ((hash >> (13 * band)) & 8191);
            const auto bucket = buckets.constFind(key);
            if (bucket == buckets.cend())
                continue;
            for (const auto &prior : *bucket) {
                if (qPopulationCount(hash ^ prior.hash) <= 4
                    && qAbs(color.red() - prior.color.red()) + qAbs(color.green() - prior.color.green())
                            + qAbs(color.blue() - prior.color.blue())
                        < 50) {
                    other = prior.row;
                    break;
                }
            }
        }
        if (other >= 0)
            match(i, other, false);
        else
            for (int band = 0; band < 5; ++band)
                buckets[(band << 13) | ((hash >> (13 * band)) & 8191)].append({ i, hash, color });
    }
    return report;
}

QJsonObject runFrameTool(const QString &python, const QString &directory, const QString &video,
                         const QStringList &arguments, const Dataset::Progress &progress)
{
    const auto script = QDir(directory).filePath("video_frames.py");
    if (!QFile::copy(":/video_frames.py", script))
        throw std::runtime_error("Cannot prepare the video preview.");
    QProcess worker;
    worker.setProcessChannelMode(QProcess::MergedChannels);
    worker.start(python, QStringList { "-B", script, video, directory } + arguments);
    if (!worker.waitForStarted())
        throw std::runtime_error(worker.errorString().toStdString());
    while (worker.state() != QProcess::NotRunning) {
        if (!progress(0, TX_NOOP("Reading video"))) {
            worker.kill();
            worker.waitForFinished();
            return { };
        }
        worker.waitForFinished(150);
    }
    QFile output(QDir(directory).filePath("result.json"));
    if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0 || !output.open(QIODevice::ReadOnly))
        throw std::runtime_error(
            ("Cannot read video.\n" + QString::fromUtf8(worker.readAll().right(1500))).toStdString());
    return QJsonDocument::fromJson(output.readAll()).object();
}

int showFrameGrid(QWidget *owner, const QString &directory, const QJsonObject &info, const QSet<int> &existing)
{
    const bool browse = info.contains("center");
    QDialog dialog(owner);
    dialog.setWindowTitle(browse ? tx("Nearby video frames") : tx("Video preview"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *title
        = new QLabel(browse ? tx("Select a frame to add. Existing frames are disabled.")
                            : tx("First samples · %1 scenes · %2 of %3 frames · estimated JPEG size %4 MiB")
                                  .arg(info.value("scenes").toInt())
                                  .arg(info.value("saved").toInt())
                                  .arg(info.value("decoded").toInt())
                                  .arg(info.value("bytes").toDouble() / 1048576., 0, 'f', 1));
    layout->addWidget(title);
    auto *grid = new QListWidget;
    grid->setViewMode(QListView::IconMode);
    grid->setResizeMode(QListView::Adjust);
    grid->setMovement(QListView::Static);
    grid->setIconSize(QSize(184, 115));
    grid->setGridSize(QSize(198, 150));
    QDir frames(QDir(directory).filePath("images/train"));
    for (const auto &name : frames.entryList({ "*.jpg" }, QDir::Files, QDir::Name)) {
        const int index = name.section('f', -1).section('.', 0, 0).toInt();
        QPixmap thumbnail(frames.filePath(name));
        auto *item = new QListWidgetItem(
            QIcon(thumbnail.scaled(grid->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)),
            tx("Frame %1").arg(index), grid);
        item->setData(Qt::UserRole, index);
        if (existing.contains(index))
            item->setFlags(Qt::NoItemFlags);
    }
    layout->addWidget(grid);
    auto *buttons = new QDialogButtonBox;
    if (browse) {
        buttons->setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *add = buttons->button(QDialogButtonBox::Ok);
        add->setText(tx("Add frame"));
        add->setEnabled(false);
        QObject::connect(grid, &QListWidget::itemSelectionChanged, &dialog,
                         [=] { add->setEnabled(!grid->selectedItems().isEmpty()); });
    } else {
        buttons->setStandardButtons(QDialogButtonBox::Close);
    }
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(850, 560);
    return dialog.exec() == QDialog::Accepted && grid->currentItem() ? grid->currentItem()->data(Qt::UserRole).toInt()
                                                                     : -1;
}
