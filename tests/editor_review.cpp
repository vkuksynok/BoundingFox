#include "editor.h"
#include "batch_prediction.h"
#include "project_tools.h"
#include "workbench_queue.h"
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QAction>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <stdexcept>

namespace {
void check(bool ok, const char *reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

void exerciseVideo(const QStringList &args)
{
    QSettings settings;
    settings.setValue("python", args[1]);
    settings.setValue("checkpoint", args[2]);
    settings.setValue("video/step", 3);
    const QFileInfo video(args[3]);
    const auto source = video.dir().filePath(video.completeBaseName() + "-frames");
    auto window = createEditor();
    window->show();
    QTimer driver;
    bool opened = false, requested = false, previewed = false, accepted = false, completed = false, overview = false;
    QObject::connect(&driver, &QTimer::timeout, window.get(), [&] {
        auto *modal = QApplication::activeModalWidget();
        if (!modal || qobject_cast<QProgressDialog *>(modal))
            return;
        const auto title = modal->windowTitle();
        if (auto *file = qobject_cast<QFileDialog *>(modal); file && !opened) {
            opened = true;
            file->setDirectory(video.absolutePath());
            file->findChild<QLineEdit *>("fileNameEdit")->setText(video.fileName());
            QMetaObject::invokeMethod(file, "accept", Qt::QueuedConnection);
        } else if (title == "Import video and autolabel" && !requested) {
            requested = true;
            modal->findChild<QDoubleSpinBox *>()->setValue(0.4);
            for (auto *button : modal->findChildren<QPushButton *>())
                if (button->text().startsWith("Preview"))
                    QTimer::singleShot(0, button, &QPushButton::click);
        } else if (title == "Video preview") {
            previewed = modal->findChild<QListWidget *>()->count() == 7;
            modal->close();
        } else if (title == "Import video and autolabel" && previewed && !accepted) {
            accepted = true;
            modal->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        } else if (title == "Dataset overview") {
            overview = true;
            modal->close();
        } else if (title == "Nearby video frames") {
            auto *grid = modal->findChild<QListWidget *>();
            grid->setCurrentRow(1);
            modal->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        } else if (auto *message = qobject_cast<QMessageBox *>(modal)) {
            qInfo("%s", qPrintable(message->text()));
            if (title == "Video project")
                completed = true;
            message->accept();
        }
    });
    driver.start(50);
    const auto trigger = [&](const QString &prefix) {
        for (auto *action : window->actions())
            if (action->text().startsWith(prefix)) {
                action->trigger();
                return;
            }
        throw std::runtime_error("Missing video action");
    };
    trigger("Import Video");
    check(completed && previewed, "Video dialog did not complete");
    trigger("Dataset overview");
    check(overview, "Overview not shown");
    trigger("Nearby video");
    auto *queue = window->findChild<QListView *>("imageQueue");
    check(queue && queue->model()->rowCount() == 8 && queue->currentIndex().row() == 1, "Nearby frame out of order");
    check(Dataset(source + "/project.sqlite").images().last().frame == 1, "Nearby frame not persisted");
    driver.stop();
}

void hold(QWidget *window, Qt::Key key)
{
    QTest::keyPress(window, key);
    for (int i = 0; i < 3; i++) {
        QKeyEvent repeat(QEvent::KeyPress, key, Qt::NoModifier, QString(QChar(ushort(key))).toLower(), true, 1);
        QApplication::sendEvent(window, &repeat);
    }
    QTest::keyRelease(window, key);
}
}

int main(int argc, char **argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setApplicationName("EditorTest");
    app.setOrganizationName("BoundingFoxTest");
    QTemporaryDir tmp;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QSettings().setValue("migrated", true);
    try {
        if (argc == 4) {
            exerciseVideo(app.arguments());
            return 0;
        }
        QDir dir(tmp.path());
        check(tmp.isValid() && dir.mkpath("images/train"), "fixture folder");
        QFile yaml(dir.filePath("data.yaml"));
        check(yaml.open(QIODevice::WriteOnly), "fixture YAML");
        yaml.write("names: [cat, dog]\ntrain: images/train\n");
        yaml.close();
        QImage frame(160, 100, QImage::Format_RGB32);
        frame.fill(Qt::gray);
        for (int i = 0; i < 9; i++)
            check(frame.save(dir.filePath(QString("images/train/%1.png").arg(i))), "fixture image");
        const auto db = dir.filePath("review.sqlite");
        check(Dataset::create(db, yaml.fileName()), "import failed");
        Dataset project(db);
        const auto detections
            = QJsonDocument::fromJson(
                  R"([{"id":0,"key":"a","confidence":0.95,"xyxy":[10,10,50,50]},{"id":1,"key":"b","confidence":0.41,"xyxy":[20,10,60,50]}])")
                  .array();
        const auto boxes = predictionBoxes(detections, { { 0, 0 }, { 1, 1 } });
        check(boxes.size() == 2, "overlapping classes were suppressed");
        for (int i = 1; i <= 4; i++)
            project.addSuggestions(i, frame.size(), { boxes.last() });
        auto images = project.images();
        check(images[0].boxes.first().confidence == 0.41, "confidence not restored");
        ImageQueueModel model(images);
        model.rebuild(ImageQueueModel::LowConfidence);
        check(model.rowCount() == 4, "wrong low confidence count");
        auto win = createEditor(db);
        win->show();
        win->activateWindow();
        QTest::qWait(100);
        check(win->windowTitle().contains("BoundingFox"), "old brand");
        auto *queue = win->findChild<QListView *>("imageQueue");
        QComboBox *filter = nullptr;
        for (auto *combo : win->findChildren<QComboBox *>())
            if (combo->findText("Unlabeled") >= 0)
                filter = combo;
        check(filter && queue, "queue not found");
        filter->setCurrentIndex(ImageQueueModel::Pending);
        hold(win.get(), Qt::Key_Y);
        check(queue->model()->rowCount() == 3, "Y auto-repeat");
        QTest::keyClick(win.get(), Qt::Key_Z, Qt::ControlModifier);
        check(queue->model()->rowCount() == 4, "approval undo failed");
        hold(win.get(), Qt::Key_N);
        check(queue->model()->rowCount() == 3, "N auto-repeat");
        filter->setCurrentIndex(ImageQueueModel::Unlabeled);
        const auto count = queue->model()->rowCount();
        hold(win.get(), Qt::Key_E);
        check(queue->model()->rowCount() == count - 1, "E auto-repeat");
        win.reset();

        Dataset other(db);
        auto first = project.images().last();
        auto stale = other.images().last();
        first.boxes.append({ 0, QRectF(1, 2, 10, 10), "manual" });
        project.save(first);
        bool conflict = false;
        try {
            other.save(stale);
        } catch (const std::runtime_error &) {
            conflict = true;
        }
        check(conflict && project.images().last().boxes.size() == 1, "stale session overwrote a box");
        auto duplicates = findDuplicates(project.images(), [](int, const QString &) { return true; });
        check(duplicates.exact == 8 && duplicates.ids.size() == 9, "identical images missed");
        check(dir.mkpath("copy/images/train"), "copy folder");
        for (const auto &image : project.images())
            check(QFile::copy(image.source, dir.filePath("copy/" + image.relative)), "copy failed");
        check(project.relocate(dir.filePath("copy")), "relink failed");
        check(project.images().first().source.contains("/copy/"), "old source links");
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
