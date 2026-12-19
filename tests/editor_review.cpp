#include "box_cards.h"
#include "editor.h"
#include "i18n.h"
#include "theme.h"
#include "batch_prediction.h"
#include "project_tools.h"
#include "workbench_queue.h"
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QFile>
#include <QAbstractItemView>
#include <QAction>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QTableWidget>
#include <QToolButton>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <algorithm>
#include <stdexcept>

namespace {
void check(bool ok, const char *reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

void configureQuickClasses(QMainWindow &win, const QVector<int> &ids, bool save = true)
{
    auto *edit = win.findChild<QToolButton *>("editQuickClasses");
    check(edit && edit->isEnabled() && edit->text() == "Edit…", "quick class editor missing or oversized");
    bool configured = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = QApplication::activeModalWidget();
        auto *count = dialog->findChild<QComboBox *>("quickClassCount");
        count->setCurrentIndex(count->findData(int(ids.size())));
        for (int i = 0; i < ids.size(); ++i) {
            auto *choice = dialog->findChild<QComboBox *>(QString("quickClassChoice%1").arg(i + 1));
            choice->setCurrentIndex(choice->findData(ids[i]));
        }
        configured = count->currentData().toInt() == ids.size();
        dialog->findChild<QDialogButtonBox *>()
            ->button(save ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)
            ->click();
    });
    edit->click();
    check(configured, "quick class count not available");
    win.activateWindow();
    QTest::qWait(30);
}

void exerciseDrawingGuides(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("guides.sqlite");
    check(Dataset::create(path, yaml), "guide fixture");
    auto win = createEditor(path);
    win->show();
    win->activateWindow();
    QTest::qWait(50);
    auto *canvas = win->findChild<QGraphicsView *>();
    auto *view = canvas->viewport();
    check(view->hasMouseTracking(), "guides need mouse tracking before the first click");
    canvas->resetTransform();
    canvas->scale(2.25, 2.25);
    QCoreApplication::processEvents();

    const auto capture = [&] { return view->grab().toImage(); };
    const auto hover = [&](QPointF p) {
        // Avoid platform cursor warping and integer screen coordinates in high-DPI tests.
        QMouseEvent move(QEvent::MouseMove, p, view->mapToGlobal(p.toPoint()), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &move);
    };
    const auto sample = [](const QImage &image, QPointF p) {
        const auto pixel = p * image.devicePixelRatio();
        return image.pixelColor(int(pixel.x()), int(pixel.y()));
    };
    const auto onGuide = [&](const QImage &image, QPointF p) {
        const auto color = sample(image, p);
        return color.blue() > color.red() + 40;
    };
    const auto checkGuides = [&](QPointF p) {
        const auto image = capture();
        const QRectF bounds = canvas->viewportTransform().mapRect(QRectF(0, 0, 160, 100))
                                  .intersected(QRectF(view->rect()));
        check(onGuide(image, {bounds.left() + 4, p.y()}) && onGuide(image, {bounds.right() - 4, p.y()}),
              "horizontal guide did not reach both visible edges");
        check(onGuide(image, {p.x(), bounds.top() + 4}) && onGuide(image, {p.x(), bounds.bottom() - 4}),
              "vertical guide did not reach both visible edges");
    };

    const QPointF first = canvas->mapFromScene(QPointF(40, 35)) + QPointF(0.5, 0.5);
    const auto plain = capture();
    QTest::keyClick(win.get(), Qt::Key_B);
    hover(first);
    checkGuides(first);
    const auto overlay = capture();
    check(sample(overlay, {first.x(), 2}) == sample(plain, {first.x(), 2}) &&
              sample(overlay, {2, first.y()}) == sample(plain, {2, first.y()}), "guides spilled into margins");
    hover(QPoint(3, 3));
    check(capture() == plain, "guides visible outside the image");

    const QPoint second = view->rect().center();
    hover(second);
    checkGuides(second);
    QTest::keyClick(win.get(), Qt::Key_B);
    check(capture() == plain, "guides still visible in selection mode");
    QTest::keyClick(win.get(), Qt::Key_B);
    checkGuides(second);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(view, &leave);
    check(capture() == plain, "guides still visible after leaving the viewport");

    QWheelEvent wheel(second, view->mapToGlobal(second), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    canvas->scale(4, 4);
    QCoreApplication::processEvents();
    const QPoint start = view->rect().center() - QPoint(30, 25);
    hover(start);
    checkGuides(start);
    const auto beforePan = canvas->mapToScene(start);
    QTest::mousePress(view, Qt::MiddleButton, Qt::NoModifier, start);
    check(!onGuide(capture(), start + QPoint(15, 0)), "guides visible while panning");
    const auto corner = start + QPoint(17, 13);
    QTest::mouseRelease(view, Qt::MiddleButton, Qt::NoModifier, corner);
    check(canvas->mapToScene(start) != beforePan, "middle-drag did not move the image");
    checkGuides(corner);
    check(Dataset(path).images().first().boxes.isEmpty(), "hover or pan created an annotation");

    const auto anchor = canvas->mapToScene(corner);
    const auto end = corner + QPoint(90, 72);
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, corner);
    QTest::mouseMove(view, end);
    checkGuides(end);
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, end);
    const auto boxes = Dataset(path).images().first().boxes;
    check(boxes.size() == 1 && boxes.first().rect == QRectF(anchor, canvas->mapToScene(end)),
          "saved corners do not match the guide positions");
}

void exerciseQuickClasses(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("quick.sqlite");
    check(Dataset::create(path, yaml), "quick classes fixture");
    Dataset project(path);
    project.ensureClasses({ "bird", "deer", "black & white", "fox" });
    auto win = createEditor(path);
    win->show();
    win->activateWindow();
    QTest::qWait(50);
    const auto button = [&](int slot) { return win->findChild<QToolButton *>(QString("quickClass%1").arg(slot)); };
    auto *category = win->findChild<QComboBox *>("selectedClass");
    auto *canvas = win->findChild<QGraphicsView *>();
    check(button(1)->isChecked() && button(4)->isVisible(), "default quick classes missing");
    QTest::keyClick(win.get(), Qt::Key_4);
    check(category->currentText() == "deer" && button(4)->isChecked(), "default key 4");
    configureQuickClasses(*win, { 5, 0, 4 });
    check(button(1)->text().contains("fox") && button(2)->text().contains("cat") && button(3)->isVisible()
              && !button(4)->isVisible(),
          "custom quick class order");
    configureQuickClasses(*win, { 3 }, false);
    check(button(3)->isVisible() && button(1)->text().contains("fox"), "cancel changed quick classes");
    QTest::keyClick(win.get(), Qt::Key_1);
    check(category->currentData().toInt() == 5 && button(1)->isChecked(), "mapped key 1");
    QTest::keyClick(win.get(), Qt::Key_4);
    check(category->currentData().toInt() == 5, "hidden quick key still active");
    QTest::keyClick(win.get(), Qt::Key_B);
    const auto start = canvas->mapFromScene(QPointF(15, 20));
    const auto end = canvas->mapFromScene(QPointF(30, 45));
    QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas->viewport(), end);
    QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    button(2)->click();
    check(category->currentData().toInt() == 0 && project.images().first().boxes.first().category == 5,
          "changing draw class altered the last box");
    QTest::keyClick(win.get(), Qt::Key_B);
    QTest::keyClick(win.get(), Qt::Key_3);
    check(project.images().first().boxes.first().category == 4, "quick reclassification failed");
    QTest::keyClick(win.get(), Qt::Key_Z, Qt::ControlModifier);
    check(project.images().first().boxes.first().category == 5 && button(1)->isChecked(), "undo did not sync buttons");
    configureQuickClasses(*win, { 4, 5 });
    check(!button(3)->isVisible() && button(2)->text().contains("fox"), "swapping quick keys");
    win.reset();
    win = createEditor(path);
    win->show();
    check(button(1)->text().contains("black & white") && button(2)->text().contains("fox") && !button(3)->isVisible(),
          "quick classes lost on reopen");
    configureQuickClasses(*win, { 3 });
    check(button(1)->isVisible() && !button(2)->isVisible(), "single class panel");
    win.reset();
    win = createEditor(path);
    win->show();
    check(button(1)->text().contains("deer") && !button(2)->isVisible(), "single class lost on reopen");
    win.reset();
    const auto names = project.classes();
    auto remaining = names;
    remaining.remove(3);
    project.updateClasses(names, remaining);
    win = createEditor(path);
    win->show();
    check(button(1)->text().contains("cat") && button(4)->isVisible(), "deleted class retained in quick panel");
}

void exerciseHiddenClasses(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("hidden.sqlite");
    check(Dataset::create(path, yaml), "hidden class fixture");
    Dataset project(path);
    auto image = project.images().first();
    image.boxes.append({ 1, QRectF(8, 8, 20, 20), "manual" });
    project.save(image);
    const auto second = project.images().at(1);
    project.addSuggestions(second.id, second.size, { { 1, QRectF(5, 5, 30, 30), "pending", "hidden-key", 0.7 } });
    auto win = createEditor(path);
    win->show();
    win->activateWindow();
    QTest::qWait(50);
    auto *labels = win->findChild<QListWidget *>("classVisibility");
    auto *indicator = win->findChild<QToolButton *>("hiddenClasses");
    auto *category = win->findChild<QComboBox *>("selectedClass");
    auto *canvas = win->findChild<QGraphicsView *>();
    check(labels && indicator && !indicator->isVisible(), "hidden class indicator shown without hidden classes");
    labels->item(1)->setCheckState(Qt::Unchecked);
    check(indicator->isVisible() && indicator->text().contains("1"), "hidden class indicator missing");
    bool asked = false;
    QTimer::singleShot(0, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            asked = true;
            box->button(QMessageBox::No)->click();
        }
    });
    QTest::keyClick(win.get(), Qt::Key_R);
    check(asked && !Dataset(path).images().first().reviewed, "reviewing with hidden boxes did not ask first");
    win->activateWindow();
    QTest::qWait(30);
    category->setCurrentIndex(category->findData(1));
    QTest::keyClick(win.get(), Qt::Key_B);
    const auto start = canvas->mapFromScene(QPointF(60, 30));
    const auto end = canvas->mapFromScene(QPointF(90, 60));
    QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas->viewport(), end);
    QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    check(Dataset(path).images().first().boxes.size() == 2, "box with a hidden class not saved");
    check(labels->item(1)->checkState() == Qt::Checked && !indicator->isVisible(),
          "drawing with a hidden class did not show it again");

    // Rejecting all pending suggestions asks first when some of them are hidden.
    QTest::keyClick(win.get(), Qt::Key_B);
    labels->item(1)->setCheckState(Qt::Unchecked);
    QTest::keyClick(win.get(), Qt::Key_D);
    QAction *rejectAll = nullptr;
    for (auto *action : win->actions())
        if (action->text() == "Reject all pending")
            rejectAll = action;
    check(rejectAll && rejectAll->isEnabled(), "reject all pending unavailable on the second image");
    // Rejected suggestions are no longer loaded as boxes.
    const auto pendingCount = [&] {
        const auto boxes = Dataset(path).images().at(1).boxes;
        return std::count_if(boxes.cbegin(), boxes.cend(), [](const Box &box) { return box.origin == "pending"; });
    };
    const auto answer = [&](bool reject) {
        asked = false;
        QTimer::singleShot(0, [&, reject] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                asked = true;
                for (auto *button : box->buttons())
                    if ((box->buttonRole(button) == QMessageBox::DestructiveRole) == reject
                        && (reject || box->standardButton(button) == QMessageBox::Cancel))
                        button->click();
            }
        });
        rejectAll->trigger();
    };
    answer(false);
    check(asked && pendingCount() == 1, "rejecting hidden suggestions did not ask first");
    answer(true);
    check(asked && pendingCount() == 0, "confirmed rejection of hidden suggestions failed");

    // A long project path must leave room for the image details in the status bar.
    win->resize(900, 600);
    QTest::qWait(30);
    auto *pathLabel = win->findChild<QLabel *>("projectPath");
    check(pathLabel && pathLabel->width() <= win->statusBar()->width() * 3 / 10 + 1,
          "project path takes too much of the status bar");
}

void exerciseDrawClassAfterRefresh(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("drawclass.sqlite");
    check(Dataset::create(path, yaml), "draw class fixture");
    auto win = createEditor(path);
    win->show();
    win->activateWindow();
    QTest::qWait(50);
    auto *category = win->findChild<QComboBox *>("selectedClass");
    auto *canvas = win->findChild<QGraphicsView *>();
    auto *labels = win->findChild<QListWidget *>("classVisibility");
    const auto drawBox = [&](QPointF from, QPointF to) {
        const auto start = canvas->mapFromScene(from);
        const auto end = canvas->mapFromScene(to);
        QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas->viewport(), end);
        QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    };
    QTest::keyClick(win.get(), Qt::Key_B);
    QTest::keyClick(win.get(), Qt::Key_1);
    drawBox({ 10, 10 }, { 30, 30 });
    // The new box stays selected. Choose another class for the next one.
    QTest::keyClick(win.get(), Qt::Key_2);
    check(category->currentData().toInt() == 1, "quick key did not choose the drawing class");
    labels->item(0)->setCheckState(Qt::Unchecked);
    labels->item(0)->setCheckState(Qt::Checked);
    check(category->currentData().toInt() == 1, "changing class visibility replaced the drawing class");
    Language::apply("uk");
    QApplication::processEvents();
    Language::apply("en");
    QApplication::processEvents();
    check(category->currentData().toInt() == 1, "changing the language replaced the drawing class");
    drawBox({ 60, 40 }, { 90, 70 });
    const auto boxes = Dataset(path).images().first().boxes;
    check(boxes.size() == 2 && boxes[0].category == 0 && boxes[1].category == 1,
          "the second box did not get the chosen class");
}

void exerciseClasses(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("manual.sqlite");
    check(Dataset::create(path, yaml), "class fixture");
    Dataset project(path);
    auto image = project.images().first();
    image.boxes.append({ 0, QRectF(8, 8, 20, 20), "manual" });
    project.save(image);
    auto win = createEditor(path);
    win->show();
    win->activateWindow();
    QTest::qWait(80);
    auto *category = win->findChild<QComboBox *>("selectedClass");
    auto *plus = win->findChild<QToolButton *>("addClass");
    auto *boxes = win->findChild<QListWidget *>("boxList");
    auto *canvas = win->findChild<QGraphicsView *>();
    check(category && plus && boxes && canvas, "manual tools missing");
    auto *quick = win->findChild<QToolButton *>("quickClass1");
    check(quick->text().contains("cat"), "another project's shortcuts leaked into this project");
    boxes->setCurrentRow(0);

    bool validation = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = QApplication::activeModalWidget();
        auto *field = dialog->findChild<QLineEdit *>("className");
        auto *ok = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        field->setText("  ");
        const bool blank = !ok->isEnabled();
        field->setText(" CAT ");
        validation = blank && !ok->isEnabled();
        field->setText("  Fox  ");
        ok->click();
    });
    plus->click();
    check(validation && category->currentText() == "Fox" && category->currentData().toInt() == 2,
          "quick add validation or selection failed");
    check(boxes->currentRow() == -1, "old box still selected");
    configureQuickClasses(*win, {2, 0});
    const auto start = canvas->mapFromScene(QPointF(55, 25));
    const auto end = canvas->mapFromScene(QPointF(85, 55));
    QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas->viewport(), end);
    QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    const auto drawn = project.images().first().boxes;
    check(drawn.size() == 2 && drawn[0].category == 0 && drawn[1].category == 2 && drawn[1].origin == "manual",
          "adding a class relabeled a selection or failed to start drawing");

    QAction *manager = nullptr;
    for (auto *action : win->actions())
        if (action->text().startsWith("Manage Classes"))
            manager = action;
    check(manager, "class manager action missing");
    bool usage = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = QApplication::activeModalWidget();
        auto *card = dialog->findChild<QWidget *>("classCard2");
        auto *remove = card->findChild<QPushButton *>("deleteClass");
        auto *rename = card->findChild<QPushButton *>("renameClass");
        usage = !remove->isEnabled() && card->property("annotations").toInt() == 1
            && dialog->findChild<QWidget *>("classCard0")->findChild<QPushButton *>("deleteClass")->isEnabled() == false;
        QTimer::singleShot(0, [] {
            auto *editor = QApplication::activeModalWidget();
            editor->findChild<QLineEdit *>("className")->setText("Red fox");
            editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        rename->click();
        // Change a color through the card's swatch.
        QTimer::singleShot(0, [] {
            auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            if (picker) {
                picker->setCurrentColor(QColor("#123456"));
                picker->accept();
            }
        });
        dialog->findChild<QWidget *>("classCard1")->findChild<QToolButton *>("classColor")->click();
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
    });
    manager->trigger();
    check(usage && category->currentText() == "Red fox" && boxes->item(1)->text().startsWith("Red fox"),
          "usage count, protection or rename failed");
    check(Dataset(path).classes().value(2) == "Red fox", "rename not persisted");
    check(Dataset(path).classColors().value(1) == QColor("#123456"), "class color not persisted");
    check(category->itemIcon(category->findData(1)).pixmap(14, 14).toImage().pixelColor(7, 7) == QColor("#123456"),
          "class color missing from the class selector");
    auto *labelTab = win->findChild<QListWidget *>("classVisibility");
    check(labelTab && labelTab->count() == 3 && labelTab->item(2)->text().startsWith("Red fox"), "labels tab missing");
    labelTab->item(0)->setCheckState(Qt::Unchecked);
    check(boxes->item(0)->foreground().color() != boxes->item(1)->foreground().color(), "hidden class not marked");
    labelTab->item(0)->setCheckState(Qt::Checked);
    check(quick->text().contains("Red fox"), "renamed class was not refreshed in quick panel");
    QTemporaryDir exports;
    check(exports.isValid(), "export folder");
    const auto out = exports.filePath("manual-export");
    project.exportTo(out);
    QFile labels(out + "/labels/train/0.txt");
    check(labels.open(QIODevice::ReadOnly) && labels.readAll().contains("\n2 "),
          "manual class missing from YOLO export");
    win.reset();

    const auto original = project.classes();
    auto withoutFox = original;
    withoutFox.remove(2);
    bool rejected = false;
    try {
        project.updateClasses(original, withoutFox);
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    check(rejected && project.classes() == original, "deleting a used class was allowed");
    auto pending = project.images().at(1);
    project.addSuggestions(pending.id, pending.size, { { 2, QRectF(1, 1, 6, 6), "pending", "test-key", 0.81 } });
    project.setImageRemoved(pending.id, true);
    auto stale = project.images().first();
    win = createEditor(path);
    win->show();
    manager = nullptr;
    for (auto *action : win->actions())
        if (action->text().startsWith("Manage Classes"))
            manager = action;
    check(manager, "class manager not restored");
    const auto stageMerge = [] {
        auto *dialog = QApplication::activeModalWidget();
        QTimer::singleShot(0, [] {
            auto *editor = QApplication::activeModalWidget();
            auto *target = editor->findChild<QComboBox *>("mergeTarget");
            target->setCurrentIndex(target->findData(1));
            editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        dialog->findChild<QWidget *>("classCard2")->findChild<QPushButton *>("mergeClass")->click();
        return dialog->findChild<QDialogButtonBox *>();
    };
    QTimer::singleShot(0, [&] { stageMerge()->button(QDialogButtonBox::Cancel)->click(); });
    manager->trigger();
    check(project.classes() == original && project.images().first().boxes[1].category == 2, "cancel committed merge");
    QTimer::singleShot(0, [&] {
        auto *buttons = stageMerge();
        QTimer::singleShot(0, [] {
            auto *confirm = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (confirm)
                confirm->button(QMessageBox::Save)->click();
        });
        buttons->button(QDialogButtonBox::Save)->click();
    });
    manager->trigger();
    check(project.classes() == withoutFox && win->findChild<QComboBox *>("selectedClass")->count() == 2,
          "merge did not update class list");
    check(win->findChild<QToolButton *>("quickClass1")->text().contains("dog"), "merged shortcut not redirected");
    win.reset();
    auto merged = Dataset(path).images(true, true);
    check(merged[0].boxes[1].category == 1 && merged[0].boxes[1].rect == drawn[1].rect && merged[1].removed
              && merged[1].boxes[0].category == 1 && merged[1].boxes[0].origin == "pending"
              && merged[1].boxes[0].confidence == 0.81,
          "merge lost a box, state, or confidence");
    rejected = false;
    try {
        project.save(stale);
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    check(rejected, "stale frame overwrote a class merge");
    const int unused = project.ensureClasses({"unused"}).first();
    check(unused > 2, "reused a deleted ID");
    project.updateClasses(project.classes(), withoutFox);
    check(project.classes() == withoutFox, "unused class was not deleted");
}

void exerciseBoxCards(const QDir &dir, const QString &yaml)
{
    const auto path = dir.filePath("cards.sqlite");
    check(Dataset::create(path, yaml), "box card fixture");
    Dataset project(path);
    auto image = project.images().first();
    image.boxes.append({ 0, QRectF(8, 8, 20, 20), "manual" });
    image.boxes.append({ 1, QRectF(60, 40, 30, 30), "manual" });
    project.save(image);
    const auto second = project.images().at(1);
    project.addSuggestions(second.id, second.size,
                           { { 0, QRectF(5, 5, 30, 30), "pending", "card-a", 0.7 },
                             { 1, QRectF(60, 5, 30, 30), "pending", "card-b", 0.6 },
                             { 1, QRectF(100, 5, 30, 30), "pending", "card-c", 0.5 } });
    auto win = createEditor(path);
    win->resize(1200, 900);
    win->show();
    win->activateWindow();
    QTest::qWait(50);
    auto *cards = dynamic_cast<BoxCards *>(win->findChild<QListWidget *>("boxList"));
    auto *category = win->findChild<QComboBox *>("selectedClass");
    auto *canvas = win->findChild<QGraphicsView *>();
    check(cards && cards->count() == 2, "box cards missing");
    using Action = BoxCards::Action;
    const auto click = [&](int row, Action action) {
        const auto area = cards->controlRect(row, action);
        check(!area.isEmpty() && cards->viewport()->rect().contains(area), "card control missing or cut off");
        QTest::mouseClick(cards->viewport(), Qt::LeftButton, Qt::NoModifier, area.center());
    };
    const auto stored = [&](int index = 0) { return Dataset(path).images().at(index).boxes; };
    const auto drag = [&](const QPointF &from, const QPointF &to) {
        const auto start = canvas->mapFromScene(from), end = canvas->mapFromScene(to);
        QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas->viewport(), end);
        QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    };
    const auto undo = [&] { QTest::keyClick(win.get(), Qt::Key_Z, Qt::ControlModifier); };
    const auto pick = [&](int row, Qt::Key direction) {
        click(row, Action::ChooseClass);
        auto *picker = cards->findChild<QComboBox *>("cardClass");
        check(picker && picker->view()->isVisible() && picker->count() == 2, "class list of a card did not open");
        check(picker->currentData().toInt() == cards->card(row).category, "class list starts at a wrong class");
        QTest::keyClick(picker->view(), direction);
        QTest::keyClick(picker->view(), Qt::Key_Return);
        check(!picker->isVisible(), "class list of a card stayed open");
        win->activateWindow();
    };

    // The class changes on the card itself, without selecting the box first.
    cards->setCurrentRow(0);
    pick(1, Qt::Key_Up);
    check(stored()[0].category == 0 && stored()[1].category == 0, "class not changed from the card");
    check(cards->currentRow() == 1 && cards->item(1)->text().startsWith("cat"), "edited card not selected or stale");
    undo();
    check(stored()[1].category == 1, "class change from a card cannot be undone");

    // In drawing mode the class chosen for the next box survives an edit on a card.
    QTest::keyClick(win.get(), Qt::Key_B);
    QTest::keyClick(win.get(), Qt::Key_2);
    pick(0, Qt::Key_Down);
    check(stored()[0].category == 1, "class not changed from the card while drawing");
    undo();
    category->setCurrentIndex(category->findData(1));
    click(0, Action::Lock);
    check(category->currentData().toInt() == 1, "a card control replaced the drawing class");
    click(0, Action::Lock);
    QTest::keyClick(win.get(), Qt::Key_B);

    // A locked box can be selected but not moved, relabeled or deleted.
    click(0, Action::Lock);
    check(cards->card(0).locked && !cards->available(0, Action::Delete), "box not locked");
    drag({ 18, 18 }, { 40, 40 });
    check(cards->currentRow() == 0 && stored()[0].rect == QRectF(8, 8, 20, 20), "locked box moved");
    drag({ 8, 8 }, { 2, 2 });
    check(stored()[0].rect == QRectF(8, 8, 20, 20), "locked box resized");
    QTest::keyClick(win.get(), Qt::Key_Delete);
    QTest::keyClick(win.get(), Qt::Key_2);
    click(0, Action::Delete);
    click(0, Action::ChooseClass);
    check(!cards->findChild<QComboBox *>("cardClass")->isVisible(), "class list opened for a locked box");
    check(stored().size() == 2 && stored()[0].category == 0, "locked box edited");
    check(category->currentData().toInt() == 0, "class selector does not match the locked box");
    click(0, Action::Lock);
    drag({ 18, 18 }, { 28, 28 });
    check(stored()[0].rect != QRectF(8, 8, 20, 20), "unlocked box does not move");
    undo();

    // A hidden box leaves the canvas but stays in the project.
    click(0, Action::Hide);
    check(cards->card(0).hidden && cards->currentRow() == -1 && stored().size() == 2, "box not hidden");
    drag({ 18, 18 }, { 28, 28 });
    check(cards->currentRow() == -1 && stored()[0].rect == QRectF(8, 8, 20, 20), "hidden box still clickable");
    bool asked = false;
    QTimer::singleShot(0, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            asked = true;
            box->button(QMessageBox::No)->click();
        }
    });
    QTest::keyClick(win.get(), Qt::Key_R);
    check(asked && !Dataset(path).images().first().reviewed, "reviewing with a hidden box did not ask first");
    win->activateWindow();
    click(0, Action::Hide);
    check(!cards->card(0).hidden, "box not shown again");

    // The menu of a card duplicates its box.
    QTimer::singleShot(0, [] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        for (auto *action : menu ? menu->actions() : QList<QAction *>())
            if (action->data().toInt() == int(Action::Duplicate)) {
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                break;
            }
    });
    click(1, Action::Menu);
    check(stored().size() == 3 && stored()[2].category == 1 && stored()[2].rect.size() == QSizeF(30, 30)
              && stored()[2].rect != stored()[1].rect && cards->currentRow() == 2,
          "box not duplicated from the card menu");
    win->activateWindow();
    QTest::qWait(30);
    const auto trash = cards->controlRect(0, Action::Delete).center();
    QTest::mouseClick(cards->viewport(), Qt::LeftButton, Qt::NoModifier, trash);
    QTest::mouseDClick(cards->viewport(), Qt::LeftButton, Qt::NoModifier, trash);
    check(stored().size() == 2 && stored()[0].category == 1, "double click deleted a wrong number of boxes");
    undo();
    check(stored().size() == 3 && stored()[0].rect == QRectF(8, 8, 20, 20), "deletion from a card cannot be undone");

    // Suggestions are approved and rejected on their own cards.
    QTest::keyClick(win.get(), Qt::Key_D);
    check(cards->count() == 3 && cards->card(1).pending, "suggestion cards missing");
    click(1, Action::Approve);
    check(cards->currentRow() == 0 && !cards->card(1).pending, "approval on a card did not move on");
    click(2, Action::Reject);
    check(cards->item(2)->isHidden(), "rejected card still shown");
    const auto left = stored(1);
    const auto count = [&](const char *origin) {
        return std::count_if(left.cbegin(), left.cend(), [&](const Box &box) { return box.origin == origin; });
    };
    check(count("approved") == 1 && count("pending") == 1, "decisions on cards not saved");
}

void exerciseVideo(const QStringList &args)
{
    QSettings settings;
    settings.setValue("python", args[1]);
    settings.setValue("checkpoint", args[2]);
    settings.setValue("video/step", 3);
    QFileInfo video(args[3]);
    const auto source = video.dir().filePath(video.completeBaseName() + "-frames");
    auto window = createEditor();
    window->show();
    QTimer driver;
    bool opened = false, requested = false, previewed = false, accepted = false, completed = false, overview = false;
    bool appended = false;
    QString startFolder;
    QObject::connect(&driver, &QTimer::timeout, window.get(), [&] {
        auto *modal = QApplication::activeModalWidget();
        if (!modal || qobject_cast<QProgressDialog *>(modal))
            return;
        const auto title = modal->windowTitle();
        if (auto *file = qobject_cast<QFileDialog *>(modal); file && !opened) {
            opened = true;
            startFolder = file->directory().absolutePath();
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
        } else if (title == "Add video to project") {
            modal->findChild<QDoubleSpinBox *>()->setValue(0.4);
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
            if (title == "Video added")
                appended = true;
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
    const auto firstFolder = video.absolutePath();
    check(QSettings().value("video/lastFolder").toString() == firstFolder, "video folder not remembered");
    video.setFile(args[4]);
    opened = false;
    trigger("Add Video");
    check(QFileInfo(startFolder) == QFileInfo(firstFolder), "video dialog did not open in the last folder");
    auto *videos = window->findChild<QComboBox *>("videoFilter");
    check(appended && videos && videos->count() == 3 && videos->isVisible(), "Missing video selector");
    auto *model = queue->model();
    check(model->rowCount() == 14 && queue->currentIndex().row() == 10
              && model->index(0, 0).data(ImageQueueModel::HeaderVideo).toInt() == 1
              && model->index(9, 0).data(ImageQueueModel::HeaderVideo).toInt() == 2,
          "Appended group or selected frame lost");
    const auto toggle = [&](int row) {
        const auto header = model->index(row, 0);
        queue->scrollTo(header);
        QApplication::processEvents();
        QTest::mouseClick(queue->viewport(), Qt::LeftButton, Qt::NoModifier, queue->visualRect(header).center());
    };
    toggle(0);
    check(model->rowCount() == 6 && queue->currentIndex().row() == 2, "Collapse did not keep current frame");
    toggle(1);
    check(model->rowCount() == 2 && !queue->currentIndex().isValid(), "Collapsed headers became frames");
    toggle(0);
    check(model->rowCount() == 10 && queue->currentIndex().row() == 1, "Cannot reopen a collapsed group");
    videos->setCurrentIndex(videos->findData(2));
    check(model->rowCount() == 4 && queue->currentIndex().row() == 0, "Individual video selection failed");
    trigger("Nearby video");
    const auto addedFrame = Dataset(source + "/project.sqlite").images().last();
    check(addedFrame.frame == 1 && addedFrame.videoId == 2 && model->rowCount() == 5, "Wrong video in nearby frames");
    videos->setCurrentIndex(0);
    check(model->rowCount() == 10, "Collapsed group state lost");
    toggle(9);
    check(model->rowCount() == 15, "Second group did not expand");
    window->activateWindow();
    queue->setFocus();
    QTest::qWait(50);
    queue->setCurrentIndex(model->index(8,0));
    check(queue->currentIndex().row()==8,"Unable to select last frame of the first group");
    QTest::keyClick(window.get(),Qt::Key_D);
    check(queue->currentIndex().row()==10,"Navigation stopped on a header");
    QTest::keyClick(window.get(),Qt::Key_A);
    check(queue->currentIndex().row()==8,"Reverse navigation stopped on a header");
    toggle(0);
    window->close();
    driver.stop();
    window.reset();
    window=createEditor(source+"/project.sqlite");
    window->show();
    queue=window->findChild<QListView *>("imageQueue");
    check(queue->model()->rowCount()==7,"Reopening forgot collapsed groups");
}

void exerciseLanguageAndTheme(QMainWindow &win)
{
    const auto menuTitles = [&] {
        QStringList titles;
        for (auto *action : win.findChild<QMenuBar *>()->actions())
            titles.append(action->text());
        return titles;
    };
    auto *filter = win.findChild<QComboBox *>("selectedClass");
    check(menuTitles().contains("Project") && filter, "English menu missing");
    Language::apply("uk");
    QApplication::processEvents();
    check(menuTitles().contains(QString::fromUtf8("Проєкт")) && menuTitles().contains(QString::fromUtf8("Вигляд")),
          "menus not translated live");
    check(win.findChild<QToolButton *>("editQuickClasses")->text() == QString::fromUtf8("Змінити…"),
          "quick class panel not translated live");
    Language::apply("en");
    QApplication::processEvents();
    check(menuTitles().contains("Project") && !menuTitles().contains(QString::fromUtf8("Проєкт")),
          "English not restored");
    Theme::apply("dark");
    check(Theme::colors().dark && QApplication::palette().color(QPalette::Window).lightness() < 80, "dark theme");
    Theme::apply("light");
    check(!Theme::colors().dark && QApplication::palette().color(QPalette::Window).lightness() > 160, "light theme");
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
        if (argc == 5) {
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
        QSet<QRgb> defaults;
        for (int id = 0; id < 400; ++id)
            defaults.insert(defaultClassColor(id).rgb());
        check(defaults.size() == 400, "default class colors repeat");
        exerciseDrawingGuides(dir, yaml.fileName());
        exerciseQuickClasses(dir, yaml.fileName());
        exerciseClasses(dir, yaml.fileName());
        exerciseHiddenClasses(dir, yaml.fileName());
        exerciseDrawClassAfterRefresh(dir, yaml.fileName());
        exerciseBoxCards(dir, yaml.fileName());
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
        exerciseLanguageAndTheme(*win);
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
