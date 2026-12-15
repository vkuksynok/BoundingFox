#include "dataset.h"
#include "workbench_queue.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCloseEvent>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QSet>
#include <QScrollArea>
#include <QScrollBar>
#include <QGraphicsRectItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProgressDialog>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QToolButton>
#include <QMenuBar>
#include <QLabel>
#include <QPushButton>
#include <QPainter>
#include <QGraphicsSimpleTextItem>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <atomic>
#include <optional>
#include <exception>
#include <functional>
#include <iterator>
#include <memory>
#include <variant>

class Canvas : public QGraphicsView {
public:
    Canvas()
    {
        setScene(&graphics);
        setBackgroundBrush(QColor("#171e1c"));
        setFrameShape(QFrame::NoFrame);
        setTransformationAnchor(AnchorUnderMouse);
        setResizeAnchor(AnchorViewCenter);
        setDragMode(ScrollHandDrag);
    }

    bool showImage(const QString &path, const QSize &expected)
    {
        endMiddlePan();
        graphics.clear();
        preview = nullptr;
        rectangles.clear();
        handles.clear();
        frame = {};
        if (path.isEmpty()) {
            setSceneRect({});
            graphics.setSceneRect({});
            return false;
        }
        QImageReader reader(path);
        reader.setAutoTransform(false);
        const auto pixmap = QPixmap::fromImage(reader.read());
        const bool valid = !pixmap.isNull() && pixmap.size() == expected;
        if (valid)
            graphics.addPixmap(pixmap);
        frame = valid ? QRectF(pixmap.rect()) : QRectF();
        graphics.setSceneRect(frame);
        fit();
        return valid;
    }

    void fit()
    {
        autoFit = true;
        setSceneRect(frame);
        if (!frame.isEmpty())
            fitInView(frame, Qt::KeepAspectRatio);
    }

    std::optional<QTransform> manualZoom() const
    {
        if (autoFit || frame.isEmpty())
            return {};
        return transform();
    }

    struct ViewState {
        QTransform zoom;
        QRectF bounds;
        QPointF center;
    };

    std::optional<ViewState> viewState() const
    {
        if (!manualZoom())
            return {};
        return ViewState{transform(), sceneRect(), mapToScene(viewport()->rect()).boundingRect().center()};
    }

    void restoreView(const std::optional<ViewState> &state)
    {
        if (!state) {
            fit();
            return;
        }
        autoFit = false;
        setSceneRect(state->bounds);
        setTransform(state->zoom);
        centerOn(state->center);
    }

    void centerReviewBox(const QRectF &box, const QTransform &zoom)
    {
        if (frame.isEmpty())
            return;
        autoFit = false;
        setTransform(zoom);
        // Leave room to center boxes at the edge of the image.
        const QRectF visible = mapToScene(viewport()->rect()).boundingRect();
        const auto marginX = visible.width() / 2 + 2;
        const auto marginY = visible.height() / 2 + 2;
        setSceneRect(frame.adjusted(-marginX, -marginY, marginX, marginY));
        centerOn(box.center());
    }

    void zoomToBox(const QRectF &box)
    {
        if (frame.isEmpty() || !box.isValid())
            return;
        const QSize available = maximumViewportSize() - QSize(verticalScrollBar()->sizeHint().width(),
                                                               horizontalScrollBar()->sizeHint().height());
        if (available.isEmpty())
            return;
        constexpr double viewportFraction = 0.8;
        const double scale = std::min(maxZoom, viewportFraction * std::min(available.width() / box.width(),
                                                                          available.height() / box.height()));
        centerReviewBox(box, QTransform::fromScale(scale, scale));
    }

    void showBoxes(const QVector<::Box> &boxes, int selected, const QString &name)
    {
        for (auto *item : rectangles)
            delete item;
        rectangles.clear();
        for (auto *handle : handles)
            delete handle;
        handles.clear();
        if (frame.isEmpty())
            return;
        for (int index = 0; index < boxes.size(); ++index) {
            if (boxes[index].origin == "rejected") {
                rectangles.append(nullptr);
                continue;
            }
            const bool pending = boxes[index].origin == "pending";
            QPen pen(pending ? QColor("#ffd465") : QColor("#a2efb0"));
            if (pending)
                pen.setStyle(Qt::DashLine);
            pen.setWidth(index == selected ? 3 : 2);
            pen.setCosmetic(true);
            auto *rectangle = graphics.addRect(boxes[index].rect, pen);
            rectangle->setZValue(index == selected ? 2 : 1);
            rectangles.append(rectangle);
        }
        if (selected >= 0 && selected < rectangles.size() && rectangles[selected]) {
            auto *tag = new QGraphicsRectItem(rectangles[selected]);
            tag->setPen(Qt::NoPen);
            tag->setBrush(QColor("#202923"));
            tag->setFlag(QGraphicsItem::ItemIgnoresTransformations);
            tag->setPos(boxes[selected].rect.topLeft());
            auto *text = new QGraphicsSimpleTextItem(name, tag);
            text->setBrush(Qt::white);
            text->setPos(4, 1);
            tag->setRect(text->boundingRect().adjusted(0, 0, 8, 2));
            for (const auto &corner : corners(boxes[selected].rect)) {
                auto *handle = graphics.addRect(-4, -4, 8, 8, QPen(Qt::black), QBrush(QColor("#ffe080")));
                handle->setFlag(QGraphicsItem::ItemIgnoresTransformations);
                handle->setPos(corner);
                handle->setZValue(3);
                handles.append(handle);
            }
        }
    }

    void updateToolCursor()
    {
        const auto toolCursor = drawing ? Qt::CrossCursor : panning ? Qt::OpenHandCursor : Qt::ArrowCursor;
        viewport()->setCursor(middlePan ? Qt::ClosedHandCursor : toolCursor);
    }

    bool drawing = false;
    bool panning = false;
    int selected = -1;
    std::function<void(int)> select;
    std::function<void(int, QRectF)> commit;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QGraphicsView::resizeEvent(event);
        if (autoFit && !frame.isEmpty())
            fit();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (!frame.isEmpty() && event->angleDelta().y()) {
            const double factor = event->angleDelta().y() > 0 ? 1.2 : 1 / 1.2;
            if (transform().m11() * factor >= 0.01 && transform().m11() * factor <= maxZoom) {
                autoFit = false;
                scale(factor, factor);
            }
        }
        event->accept();
    }

    bool viewportEvent(QEvent *event) override
    {
        if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide)
            endMiddlePan();
        return QGraphicsView::viewportEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && !frame.isEmpty() && !middlePan) {
            fit();
            event->accept();
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            mousePressEvent(event);
            return;
        }
        QGraphicsView::mouseDoubleClickEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton && !frame.isEmpty() && event->buttons() == Qt::MiddleButton) {
            middlePan = event->pos();
            updateToolCursor();
            event->accept();
            return;
        }
        if (middlePan) {
            event->accept();
            return;
        }
        const auto point = mapToScene(event->pos());
        if (event->button() != Qt::LeftButton || frame.isEmpty() || panning) {
            QGraphicsView::mousePressEvent(event);
            return;
        }
        if (drawing && frame.contains(point)) {
            start(point, QRectF(point, point), -1);
            return;
        }
        if (selected >= 0 && selected < rectangles.size() && rectangles[selected]) {
            const auto rect = rectangles[selected]->rect();
            const auto positions = corners(rect);
            int closest = -1;
            int closestDistance = 11;
            for (int index = 0; index < int(positions.size()); ++index) {
                const int distance = (event->pos() - mapFromScene(positions[index])).manhattanLength();
                if (distance < closestDistance) {
                    closestDistance = distance;
                    closest = index;
                }
            }
            if (closest >= 0) {
                start(point, rect, selected, closest);
                return;
            }
        }
        for (int i = rectangles.size() - 1; i >= 0; --i) {
            if (!rectangles[i])
                continue;
            const auto rect = rectangles[i]->rect();
            if (rect.contains(point)) {
                select(i);
                start(point, rect, i);
                return;
            }
        }
        QGraphicsView::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (middlePan) {
            if (event->buttons().testFlag(Qt::MiddleButton))
                panTo(event->pos());
            else
                endMiddlePan();
            event->accept();
            return;
        }
        if (!preview) {
            QGraphicsView::mouseMoveEvent(event);
            return;
        }
        const auto point = mapToScene(event->pos());
        QRectF rect;
        if (point == anchor) {
            preview->setRect(original);
            return;
        }
        if (editing < 0) {
            rect = QRectF(anchor, bounded(point)).normalized();
        } else if (resizeCorner) {
            const auto positions = corners(original);
            const auto dragged = positions[*resizeCorner] + (point - anchor);
            rect = QRectF(positions[(*resizeCorner + 2) % positions.size()], bounded(dragged)).normalized();
        } else {
            const auto position = original.topLeft() + point - anchor;
            rect = QRectF(QPointF(qBound(0.0, position.x(), double(frame.width() - original.width())),
                                 qBound(0.0, position.y(), double(frame.height() - original.height()))),
                          original.size());
        }
        preview->setRect(rect);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (middlePan) {
            if (event->button() == Qt::MiddleButton) {
                panTo(event->pos());
                endMiddlePan();
            }
            event->accept();
            return;
        }
        if (!preview || event->button() != Qt::LeftButton) {
            QGraphicsView::mouseReleaseEvent(event);
            return;
        }
        mouseMoveEvent(event);
        const auto rect = preview->rect();
        delete preview;
        preview = nullptr;
        if (rect.width() >= 1 && rect.height() >= 1 && (editing < 0 || rect != original))
            commit(editing, rect);
    }

private:
    void panTo(const QPoint &position)
    {
        const QPoint delta = position - *middlePan;
        middlePan = position;
        auto *horizontal = horizontalScrollBar();
        auto *vertical = verticalScrollBar();
        horizontal->setValue(horizontal->value() + (isRightToLeft() ? delta.x() : -delta.x()));
        vertical->setValue(vertical->value() - delta.y());
    }

    void endMiddlePan()
    {
        if (middlePan) {
            middlePan.reset();
            updateToolCursor();
        }
    }

    QPointF bounded(const QPointF &point) const
    {
        return {qBound(0.0, point.x(), frame.right()), qBound(0.0, point.y(), frame.bottom())};
    }

    static std::array<QPointF, 4> corners(const QRectF &rect)
    {
        return {rect.topLeft(), rect.topRight(), rect.bottomRight(), rect.bottomLeft()};
    }

    void start(const QPointF &point, const QRectF &rect, int index, std::optional<int> corner = {})
    {
        anchor = point;
        original = rect;
        editing = index;
        resizeCorner = corner;
        QPen pen(Qt::white, 2, Qt::DashLine);
        pen.setCosmetic(true);
        preview = graphics.addRect(rect, pen);
        preview->setZValue(4);
    }

    static constexpr double maxZoom = 40.0;
    std::optional<QPoint> middlePan;
    bool autoFit = true;
    QGraphicsScene graphics;
    QVector<QGraphicsRectItem *> rectangles;
    QVector<QGraphicsRectItem *> handles;
    QRectF frame;
    QPointF anchor;
    QRectF original;
    QGraphicsRectItem *preview = nullptr;
    int editing = -1;
    std::optional<int> resizeCorner;
};

class Window : public QMainWindow {
public:
    Window()
    {
        setWindowTitle("YOLO Annotator");
        checkpoint = settings.value("checkpoint").toString();
        python = settings.value("python").toString();
        resize(1250, 800);
        menu = new QMenuBar;
        menu->setNativeMenuBar(false);
        menu->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        auto *projectMenu = menu->addMenu("Project");
        auto *editMenu = menu->addMenu("Edit");
        auto *modelMenu = menu->addMenu("Model");
        action(projectMenu, "Import Dataset", QKeySequence("Ctrl+I"), [this] {
            const auto yaml = QFileDialog::getOpenFileName(this, "Open dataset YAML", {}, "YAML (*.yaml *.yml)");
            if (yaml.isEmpty())
                return;
            QFileDialog dialog(this, "Create project database", QFileInfo(yaml).absolutePath());
            dialog.setAcceptMode(QFileDialog::AcceptSave);
            dialog.setFileMode(QFileDialog::AnyFile);
            dialog.setNameFilters({"All files (*)", "SQLite databases (*.sqlite *.sqlite3 *.db *.sql)"});
            dialog.setDefaultSuffix("sqlite");
            dialog.setOption(QFileDialog::DontConfirmOverwrite);
            if (dialog.exec() == QDialog::Accepted)
                importDataset(yaml, dialog.selectedFiles().constFirst());
        });
        action(projectMenu, "Open Project", QKeySequence::Open, [this] {
            const auto path = QFileDialog::getOpenFileName(this, "Open project database", {}, "SQLite databases (*.sqlite *.sqlite3 *.db *.sql);;All files (*)");
            if (!path.isEmpty())
                openProject(path);
        });
        auto *recent = projectMenu->addMenu("Open Recent");
        connect(recent, &QMenu::aboutToShow, this, [this, recent] {
            recent->clear();
            const auto paths = settings.value("recentProjects").toStringList();
            if (paths.isEmpty())
                recent->addAction("No recent projects")->setEnabled(false);
            for (const auto &path : paths) {
                auto *entry = recent->addAction(QString(path).replace('&', "&&"));
                entry->setEnabled(QFileInfo(path).isFile());
                connect(entry, &QAction::triggered, this, [this, path] {
                    guarded([this, path] { openProject(path); });
                });
            }
        });
        action(projectMenu, "Export", QKeySequence("Ctrl+E"), [this] {
            if (!dataset)
                return;
            bool ok;
            const auto path = QInputDialog::getText(this, "Export dataset", "New directory path", QLineEdit::Normal,
                                                    {}, &ok);
            if (ok && !path.trimmed().isEmpty()) {
                const auto source = projectPath;
                const auto destination = path.trimmed();
                QString summary;
                runWithProgress("Export dataset", [&](const Dataset::Progress &progress) {
                    summary = Dataset(source).exportTo(destination, progress);
                });
                if (!summary.isNull())
                    QMessageBox::information(this, "Export complete", summary);
            }
        });
        auto *autoLabel = action(modelMenu, "Autolabel Image", QKeySequence("Ctrl+L"), [this] { autolabel(); });
        autoLabel->setToolTip("Run the selected local .pt model on the current image.");
        action(modelMenu, "Autolabel All Images", {}, [this] { autolabelAll(); });
        chooseModelAction = action(modelMenu, "Choose .pt Model", {}, [this] { chooseModel(); });
        approve = action(editMenu, "Approve Box", QKeySequence("Y"), [this] { review(ReviewAction::Approve); });
        reject = action(editMenu, "Reject Box", QKeySequence("N"), [this] { review(ReviewAction::Reject); });
        rejectAll = action(editMenu, "Reject all pending", {}, [this] { review(ReviewAction::RejectAllPending); });
        rejectAll->setToolTip("Reject all pending suggestions on the current image.");
        rejectProject = action(editMenu, "Reject all pending in project…", {}, [this] { confirmProjectRejection(); });
        selectTool = action(editMenu, "Select", {}, [this] { setTool(selectTool); });
        drawTool = action(editMenu, "Draw Box", QKeySequence("B"), [this] {
            setTool(canvas.drawing ? selectTool : drawTool);
        });
        panTool = action(editMenu, "Pan", {}, [this] { setTool(panTool); });
        for (auto *tool : {selectTool, drawTool, panTool})
            tool->setCheckable(true);
        setTool(selectTool);
        connect(&category, QOverload<int>::of(&QComboBox::activated), this, [this] {
            guarded([this] { applyClass(); });
        });
        deleteBox = action(editMenu, "Delete Box", QKeySequence(Qt::Key_Delete), [this] {
            const int row = boxList.currentRow();
            if (current() && row >= 0 && current()->boxes[row].origin != "rejected") {
                const bool modelBox = !current()->boxes[row].suggestionKey.isEmpty();
                change([&](Image &image) {
                    if (modelBox)
                        image.boxes[row].origin = "rejected";
                    else
                        image.boxes.removeAt(row);
                });
                statusBar()->showMessage(modelBox ? "Rejected model box. Undo restores it." : "Deleted box. Undo restores it.");
            }
        });
        deleteBox->setAutoRepeat(false);
        deleteBox->setToolTip("Delete the selected box (Del)");
        action(editMenu, "Mark Empty", QKeySequence("E"), [this] {
            if (current() && std::none_of(current()->boxes.begin(), current()->boxes.end(),
                                          [](const ::Box &box) { return box.origin != "rejected"; }))
                change([](Image &image) { image.empty = true; });
        });
        removeImage = action(editMenu, "Remove image from dataset", {}, [this] {
            if (!current())
                return;
            const auto name = current()->relative;
            change([](Image &image) { image.removed = true; });
            statusBar()->showMessage(QString("Removed %1 from the dataset. Undo restores it.").arg(name));
        });
        removeImage->setToolTip("Exclude this image from the project and future exports. Undo restores it.");
        action(editMenu, "Label Issues", {}, [this] {
            if (!current() || current()->issues.isEmpty()) {
                QMessageBox::information(this, "Label issues", "No unresolved label issues for this image.");
                return;
            }
            if (QMessageBox::question(this, "Discard invalid rows?", current()->issues.join('\n')) == QMessageBox::Yes)
                change([](Image &image) { image.issues.clear(); });
        });
        undoAction = action(editMenu, "Undo", QKeySequence::Undo, [this] { restore(undo, redo); });
        undoAction->setToolTip("Undo the last edit (Ctrl+Z)");
        redoAction = action(editMenu, "Redo", QKeySequence::Redo, [this] { restore(redo, undo); });
        action(editMenu, "Previous Image", QKeySequence("A"), [this] { stepImage(-1); });
        action(editMenu, "Next Image", QKeySequence("D"), [this] { stepImage(1); });
        action(editMenu, "Previous Class", QKeySequence("["), [this] {
            category.setCurrentIndex(qMax(0, category.currentIndex() - 1));
            applyClass();
        });
        action(editMenu, "Next Class", QKeySequence("]"), [this] {
            category.setCurrentIndex(qMin(category.count() - 1, category.currentIndex() + 1));
            applyClass();
        });
        buildWorkbench();
        saveTimer.setInterval(350);
        saveTimer.setSingleShot(true);
        connect(&saveTimer, &QTimer::timeout, this, &Window::savePosition);
        connect(queue.verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { saveTimer.start(); });
        refresh(-1);
        connect(queue.selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { showQueueImage(); });
        connect(&pendingOnly, &QCheckBox::toggled, this, [this] { refreshQueue(row()); });
        connect(&boxList, &QListWidget::currentRowChanged, this, [this](int selection) {
            canvas.selected = selection;
            if (current()) {
                if (selection >= 0)
                    category.setCurrentIndex(category.findData(current()->boxes[selection].category));
                updateSelection(selection);
            }
        });
        connect(&boxList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
            const int index = boxList.row(item);
            if (current() && index >= 0 && index < current()->boxes.size())
                canvas.zoomToBox(current()->boxes[index].rect);
        });
        canvas.select = [this](int selection) { boxList.setCurrentRow(selection); };
        canvas.commit = [this](int index, const QRectF &rect) {
            guarded([&] {
                if (!current() || category.currentIndex() < 0)
                    return;
                const int selectedAfter = index < 0 ? current()->boxes.size() : index;
                change([&](Image &image) {
                    if (index < 0) {
                        image.boxes.append({category.currentData().toInt(), rect, "manual"});
                        image.empty = false;
                    } else {
                        image.boxes[index].rect = rect;
                    }
                }, false, selectedAfter);
            });
        };
    }

    void openProject(const QString &path)
    {
        auto project = std::make_unique<Dataset>(path);
        auto loaded = project->images();
        const auto classes = project->classes();

        savePosition();
        projectPath = QFileInfo(path).canonicalFilePath();
        positionKey = "queuePositions/" + QString::fromLatin1(QUrl::toPercentEncoding(projectPath));
        const auto saved = settings.value(positionKey).toMap();
        dataset = std::move(project);
        images = std::move(loaded);
        undo.clear();
        redo.clear();
        category.clear();
        for (auto it = classes.begin(); it != classes.end(); ++it)
            category.addItem(it.value(), it.key());
        {
            const QSignalBlocker block(&pendingOnly);
            pendingOnly.setChecked(saved.value("pendingOnly").toBool());
        }
        refreshQueue(sourceRowForId(saved.value("imageId").toInt()), -1, true);
        scrollToRestore = saved;
        if (isVisible())
            restoreScroll();

        setWindowTitle(QFileInfo(path).fileName() + " — YOLO Annotator");
        projectName->setText(QFileInfo(path).fileName());
        modelMapping.clear();
        auto paths = settings.value("recentProjects").toStringList();
        paths.removeAll(projectPath);
        paths.prepend(projectPath);
        settings.setValue("recentProjects", QStringList(paths.mid(0, 10)));
        settings.sync();
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QMainWindow::showEvent(event);
        restoreScroll();
    }

    void closeEvent(QCloseEvent *event) override
    {
        savePosition();
        QMainWindow::closeEvent(event);
    }

private:
    int sourceRowForId(int id) const
    {
        const auto it = std::lower_bound(images.cbegin(), images.cend(), id,
            [](const Image &image, int value) { return image.id < value; });
        return int(it - images.cbegin());
    }

    void savePosition()
    {
        saveTimer.stop();
        if (!dataset || scrollToRestore)
            return;
        QVariantMap position;
        position.insert("pendingOnly", pendingOnly.isChecked());
        if (current())
            position.insert("imageId", current()->id);
        const auto top = queue.indexAt(QPoint(1, 0));
        if (top.isValid()) {
            position.insert("topId", images[top.data(Qt::UserRole).toInt()].id);
            position.insert("topOffset", queue.visualRect(top).top());
        }
        settings.setValue(positionKey, position);
        settings.sync();
    }

    void restoreScroll()
    {
        if (!scrollToRestore)
            return;
        queue.doItemsLayout();
        const int id = scrollToRestore->value("topId").toInt();
        if (id > 0) {
            const auto top = queueModel.nearest(sourceRowForId(id));
            if (top.isValid()) {
                auto *bar = queue.verticalScrollBar();
                bar->setValue(bar->value() + queue.visualRect(top).top() - scrollToRestore->value("topOffset").toInt());
            }
        } else if (queue.currentIndex().isValid()) {
            queue.scrollTo(queue.currentIndex());
        }
        scrollToRestore.reset();
    }

    void setTool(QAction *active)
    {
        canvas.drawing = active == drawTool;
        canvas.panning = active == panTool;
        for (auto *tool : {selectTool, drawTool, panTool})
            tool->setChecked(tool == active);
        canvas.updateToolCursor();
    }

    void buildWorkbench();
    void updateSelection(int selected)
    {
        const auto *box = current() && selected >= 0 ? &current()->boxes.at(selected) : nullptr;
        const bool pending = box && box->origin == "pending";
        approve->setEnabled(pending);
        reject->setEnabled(pending);
        deleteBox->setEnabled(box && box->origin != "rejected");
        canvas.selected = selected;
        if (current()) {
            const QString name = selected < 0 ? QString() :
                category.itemText(category.findData(current()->boxes[selected].category));
            canvas.showBoxes(current()->boxes, selected, name);
        }
    }

    void updateModelIndicator()
    {
        const QString path = QDir::toNativeSeparators(checkpoint);
        if (path.isEmpty()) {
            chooseModelAction->setIconText("No autolabel model selected");
            chooseModelAction->setToolTip("Choose a local .pt model for autolabeling");
            return;
        }
        const auto shortPath = fontMetrics().elidedText(path, Qt::ElideLeft, 320);
        const auto prefix = QFileInfo(checkpoint).isFile() ? QString("Autolabel model") : QString("Missing autolabel model");
        chooseModelAction->setIconText(prefix + " · " + QString(shortPath).replace('&', "&&"));
        chooseModelAction->setToolTip(path + "\nClick to choose another .pt model");
    }

    bool chooseModel()
    {
        const auto chosen = QFileDialog::getOpenFileName(this, "Choose local YOLO checkpoint",
            settings.value("checkpoint").toString(), "YOLO checkpoint (*.pt)");
        if (chosen.isEmpty())
            return false;
        const auto trainingPython = QDir::home().filePath("src/pt_install/pytorch_env/bin/python");
        const auto fallback = QFileInfo(trainingPython).isExecutable()
            ? trainingPython : QStandardPaths::findExecutable("python3");
        bool ok = false;
        const auto interpreter = QInputDialog::getText(this, "Python environment",
            "Python executable with Ultralytics and PyTorch", QLineEdit::Normal,
            settings.value("python", fallback).toString(), &ok).trimmed();
        if (!ok || interpreter.isEmpty())
            return false;
        checkpoint = chosen;
        python = interpreter;
        settings.setValue("checkpoint", checkpoint);
        settings.setValue("python", python);
        modelMapping.clear();
        updateModelIndicator();
        return true;
    }

    std::optional<double> chooseConfidence(const QString &title, const QString &scope)
    {
        const QFileInfo model(checkpoint);
        const auto key = "modelConfidence/" + QString::fromLatin1(QUrl::toPercentEncoding(model.canonicalFilePath()));
        QInputDialog dialog(this);
        dialog.setWindowTitle(title);
        dialog.setLabelText(QString("Run %1 on %2.\n\nMinimum detection confidence (0–1)")
                                .arg(model.fileName(), scope));
        dialog.setInputMode(QInputDialog::DoubleInput);
        dialog.setDoubleDecimals(2);
        dialog.setDoubleRange(0.0, 1.0);
        dialog.setDoubleStep(0.05);
        dialog.setDoubleValue(settings.value(key, 0.25).toDouble());
        dialog.setOkButtonText("Run");
        if (dialog.exec() != QDialog::Accepted)
            return std::nullopt;
        const double confidence = dialog.doubleValue();
        settings.setValue(key, confidence);
        return confidence;
    }

    void autolabel()
    {
        if (!current() || ((!QFileInfo(checkpoint).isFile() || python.isEmpty()) && !chooseModel()))
            return;
        const auto confidence = chooseConfidence("Autolabel image", "the current image");
        if (!confidence)
            return;
        const auto source = current()->source;
        const auto size = current()->size;
        QJsonDocument predictions;
        runWithProgress("Run YOLO checkpoint", [&](const Dataset::Progress &progress) {
            predictions = predict(source, *confidence, progress);
        });
        if (predictions.isNull())
            return;
        const auto payload = predictions.object();
        const auto dimensions = payload.value("size").toArray();
        if (dimensions.size() != 2 || dimensions[0].toInt() != size.height() ||
            dimensions[1].toInt() != size.width())
            throw std::runtime_error("Model image dimensions differ from the annotation project.");
        const auto detections = payload.value("boxes").toArray();
        if (detections.isEmpty()) {
            statusBar()->showMessage("No detections from the selected model.");
            return;
        }
        if (!mapClasses(detections))
            return;
        const auto previous = location();
        const auto additions = dataset->addSuggestions(current()->id, size, predictionBoxes(detections, modelMapping));
        if (!additions.isEmpty()) {
            const int first = current()->boxes.size();
            undo.append({*current(), previous});
            redo.clear();
            current()->boxes += additions;
            refreshQueue(previous.imageRow, first, false, previous.imageRow);
        }
        statusBar()->showMessage(QString("%1 new pending suggestions").arg(additions.size()));
    }

    static QVector<::Box> predictionBoxes(const QJsonArray &detections, const QMap<int, int> &mapping)
    {
        struct Candidate { ::Box box; double confidence; };
        QVector<Candidate> candidates;
        for (const auto &value : detections) {
            const auto detection = value.toObject();
            const auto key = detection.value("key").toString();
            const auto id = mapping.value(detection.value("id").toInt(-1), -1);
            const auto xyxy = detection.value("xyxy").toArray();
            if (id < 0 || key.isEmpty() || xyxy.size() != 4)
                continue;
            const QRectF rect(QPointF(xyxy[0].toDouble(), xyxy[1].toDouble()),
                              QPointF(xyxy[2].toDouble(), xyxy[3].toDouble()));
            if (!rect.isValid())
                continue;
            candidates.append({{id, rect, "pending", key}, detection.value("confidence").toDouble()});
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
            return a.confidence > b.confidence;
        });
        QVector<::Box> additions;
        for (const auto &candidate : candidates) {
            const auto &box = candidate.box;
            const bool overlaps = std::any_of(additions.cbegin(), additions.cend(), [&](const ::Box &other) {
                return overlapsAtLeast(box.rect, other.rect, 0.5);
            });
            if (overlaps)
                continue;
            additions.append(box);
        }
        return additions;
    }

    void autolabelAll()
    {
        if (!queueModel.totalImages() || ((!QFileInfo(checkpoint).isFile() || python.isEmpty()) && !chooseModel()))
            return;
        const auto confidence = chooseConfidence("Autolabel all images",
            QString("all %1 images across every split").arg(queueModel.totalImages()));
        if (!confidence)
            return;
        QVector<Image> snapshot;
        snapshot.reserve(queueModel.totalImages());
        std::copy_if(images.cbegin(), images.cend(), std::back_inserter(snapshot),
                     [](const Image &image) { return !image.removed; });
        const auto path = projectPath;
        QMap<int, QVector<::Box>> saved;
        int processed = 0;
        int skipped = 0;
        QString failure;
        try {
            runWithProgress("Autolabel all images", [&](const Dataset::Progress &progress) {
                batchPredict(path, snapshot, *confidence, progress, saved, processed, skipped);
            });
        } catch (const std::exception &error) {
            failure = QString::fromUtf8(error.what());
        }
        int added = 0;
        for (auto entry = saved.cbegin(); entry != saved.cend(); ++entry) {
            images[sourceRowForId(entry.key())].boxes += entry.value();
            added += entry.value().size();
        }
        for (auto *history : {&undo, &redo}) {
            for (auto &entry : *history) {
                auto *image = std::get_if<Image>(&entry.state);
                if (!image)
                    continue;
                const auto additions = saved.constFind(image->id);
                if (additions == saved.cend())
                    continue;
                for (const auto &box : additions.value()) {
                    auto &previous = image->boxes;
                    if (std::none_of(previous.cbegin(), previous.cend(), [&](const ::Box &item) {
                            return item.suggestionKey == box.suggestionKey;
                        }))
                        previous.append(box);
                }
            }
        }
        refreshQueue(row(), boxList.currentRow());
        const auto summary = QString("Processed %1 of %2 images. Saved %3 pending suggestions. Skipped %4 unreadable or changed images.")
                                 .arg(processed).arg(snapshot.size()).arg(added).arg(skipped);
        statusBar()->showMessage(summary);
        if (!failure.isEmpty())
            throw std::runtime_error((summary + "\n" + failure).toStdString());
    }

    void batchPredict(const QString &path, const QVector<Image> &snapshot, double confidence,
                      const Dataset::Progress &progress, QMap<int, QVector<::Box>> &saved,
                      int &processed, int &skipped)
    {
        QFile script(":/predict.py");
        QTemporaryDir job;
        if (!job.isValid() || !script.open(QIODevice::ReadOnly))
            throw std::runtime_error("Cannot prepare local inference.");
        QFile manifest(job.filePath("images.jsonl"));
        if (!manifest.open(QIODevice::WriteOnly))
            throw std::runtime_error(manifest.errorString().toStdString());
        for (const auto &image : snapshot) {
            const auto line = QJsonDocument(QJsonArray{image.source}).toJson(QJsonDocument::Compact) + '\n';
            if (manifest.write(line) != line.size())
                throw std::runtime_error(manifest.errorString().toStdString());
        }
        if (!manifest.flush())
            throw std::runtime_error(manifest.errorString().toStdString());
        manifest.close();
        QFile results(job.filePath("results.jsonl"));
        if (!results.open(QIODevice::ReadWrite))
            throw std::runtime_error(results.errorString().toStdString());
        Dataset project(path);
        QProcess process;
        const auto log = job.filePath("python.log");
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.setStandardOutputFile(log);
        process.start(python, {"-c", QString::fromUtf8(script.readAll()), "--batch",
                              "--conf", QString::number(confidence, 'f', 2),
                              checkpoint, manifest.fileName(), results.fileName()});
        if (!process.waitForStarted())
            throw std::runtime_error(process.errorString().toStdString());
        QMap<int, int> mapping;
        bool mapped = false;
        const auto stop = [&] {
            if (process.state() != QProcess::NotRunning) {
                process.kill();
                process.waitForFinished();
            }
        };
        try {
            QByteArray buffer;
            while (true) {
                const auto stage = QString("Autolabeling %1 images").arg(snapshot.size());
                if (!progress(processed, stage)) {
                    stop();
                    return;
                }
                buffer.append(results.readAll());
                int start = 0;
                while (true) {
                    const int end = buffer.indexOf('\n', start);
                    if (end < 0)
                        break;
                    if (!progress(processed, stage)) {
                        stop();
                        return;
                    }
                    const auto record = QJsonDocument::fromJson(buffer.mid(start, end - start)).object();
                    start = end + 1;
                    if (!mapped) {
                        bool accepted = false;
                        const auto classes = record.value("classes");
                        if (!classes.isArray())
                            throw std::runtime_error("Model did not provide a class list.");
                        std::exception_ptr mappingFailure;
                        QMetaObject::invokeMethod(this, [&] {
                            try {
                                accepted = mapClasses(classes.toArray());
                                mapping = modelMapping;
                            } catch (...) {
                                mappingFailure = std::current_exception();
                            }
                        }, Qt::BlockingQueuedConnection);
                        if (mappingFailure)
                            std::rethrow_exception(mappingFailure);
                        if (!accepted || std::none_of(mapping.cbegin(), mapping.cend(), [](int id) { return id >= 0; })) {
                            stop();
                            return;
                        }
                        mapped = true;
                        if (process.write("start\n") < 0)
                            throw std::runtime_error("Cannot start batch inference.");
                        process.closeWriteChannel();
                        continue;
                    }
                    const int index = record.value("index").toInt(-1);
                    if (index < 0 || index != processed || index >= snapshot.size())
                        throw std::runtime_error("Unexpected image index in model output.");
                    const auto &image = snapshot[index];
                    ++processed;
                    const auto dimensions = record.value("size").toArray();
                    if (record.contains("error") || dimensions.size() != 2 ||
                        dimensions[0].toInt() != image.size.height() ||
                        dimensions[1].toInt() != image.size.width()) {
                        ++skipped;
                        continue;
                    }
                    const auto detections = record.value("boxes");
                    if (!detections.isArray())
                        throw std::runtime_error("Invalid batch model result.");
                    auto additions = project.addSuggestions(image.id, image.size,
                        predictionBoxes(detections.toArray(), mapping));
                    if (!additions.isEmpty())
                        saved.insert(image.id, std::move(additions));
                }
                buffer.remove(0, start);
                if (process.state() == QProcess::NotRunning && results.atEnd())
                    break;
                process.waitForFinished(150);
            }
            if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                QFile details(log);
                details.open(QIODevice::ReadOnly);
                details.seek(qMax<qint64>(0, details.size() - 2500));
                throw std::runtime_error(("Model inference failed.\n" + QString::fromUtf8(details.readAll())).toStdString());
            }
            if (!mapped || processed != snapshot.size())
                throw std::runtime_error("Model stopped before returning all image results.");
        } catch (...) {
            stop();
            throw;
        }
    }

    QJsonDocument predict(const QString &source, double confidence, const Dataset::Progress &progress)
    {
        QFile script(":/predict.py");
        QTemporaryDir job;
        if (!job.isValid() || !script.open(QIODevice::ReadOnly))
            throw std::runtime_error("Cannot prepare local inference.");
        const auto output = job.filePath("predictions.json");
        const auto log = job.filePath("python.log");
        QProcess process;
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.setStandardOutputFile(log);
        process.start(python, {"-c", QString::fromUtf8(script.readAll()), "--conf",
                              QString::number(confidence, 'f', 2), checkpoint, source, output});
        if (!process.waitForStarted())
            throw std::runtime_error(process.errorString().toStdString());
        while (process.state() != QProcess::NotRunning) {
            if (!progress(0, "Running model on current image")) {
                process.kill();
                process.waitForFinished();
                return {};
            }
            process.waitForFinished(150);
        }
        if (!progress(1, "Model finished"))
            return {};
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            QFile details(log);
            details.open(QIODevice::ReadOnly);
            details.seek(qMax<qint64>(0, details.size() - 2500));
            throw std::runtime_error(("Model inference failed.\n" + QString::fromUtf8(details.readAll())).toStdString());
        }
        QFile result(output);
        if (!result.open(QIODevice::ReadOnly))
            throw std::runtime_error("The model did not write its predictions.");
        const auto document = QJsonDocument::fromJson(result.readAll());
        if (!document.isObject() || !document.object().value("boxes").isArray())
            throw std::runtime_error("The model returned an invalid result.");
        return document;
    }

    bool mapClasses(const QJsonArray &detections)
    {
        QMap<int, QString> unmapped;
        for (const auto &value : detections) {
            const auto detection = value.toObject();
            const int id = detection.value("id").toInt();
            if (!modelMapping.contains(id))
                unmapped.insert(id, detection.value("name").toString());
        }
        if (unmapped.isEmpty())
            return true;
        auto *parent = QApplication::activeModalWidget();
        QDialog dialog(parent ? parent : this);
        dialog.setWindowTitle("Map model classes to dataset classes");
        auto *layout = new QVBoxLayout(&dialog);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto *content = new QWidget;
        auto *form = new QFormLayout(content);
        constexpr int copyClass = -2;
        constexpr int createClass = -3;
        struct ClassChoice {
            QComboBox *target;
            QLineEdit *name;
        };
        QMap<int, ClassChoice> picks;
        for (auto entry = unmapped.cbegin(); entry != unmapped.cend(); ++entry) {
            auto *row = new QWidget;
            auto *rowLayout = new QVBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            auto *pick = new QComboBox;
            auto *nameEdit = new QLineEdit;
            nameEdit->setPlaceholderText("New class name");
            nameEdit->hide();
            pick->addItem("Skip this class", -1);
            for (int index = 0; index < category.count(); ++index) {
                const auto name = category.itemText(index);
                pick->addItem(name, category.itemData(index));
                if (name.compare(entry.value(), Qt::CaseInsensitive) == 0)
                    pick->setCurrentIndex(pick->count() - 1);
            }
            if (!entry.value().trimmed().isEmpty())
                pick->addItem(QString("Copy model class: %1").arg(entry.value()), copyClass);
            pick->addItem("Create new class…", createClass);
            connect(pick, QOverload<int>::of(&QComboBox::currentIndexChanged), nameEdit, [=] {
                const bool custom = pick->currentData().toInt() == createClass;
                nameEdit->setVisible(custom);
                if (custom)
                    nameEdit->setFocus();
            });
            rowLayout->addWidget(pick);
            rowLayout->addWidget(nameEdit);
            form->addRow(QString("%1 (%2)").arg(entry.value()).arg(entry.key()), row);
            picks.insert(entry.key(), {pick, nameEdit});
        }
        scroll->setWidget(content);
        layout->addWidget(scroll);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            for (const auto &choice : picks) {
                if (choice.target->currentData().toInt() == createClass && choice.name->text().trimmed().isEmpty()) {
                    QMessageBox::information(&dialog, "New class name", "Enter a name for the new class.");
                    choice.name->setFocus();
                    return;
                }
            }
            dialog.accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.resize(525, 350);
        if (dialog.exec() != QDialog::Accepted)
            return false;
        QStringList requestedNames;
        QVector<int> modelIds;
        QMap<int, int> selectedMapping;
        for (auto pick = picks.cbegin(); pick != picks.cend(); ++pick) {
            const int selection = pick.value().target->currentData().toInt();
            if (selection == copyClass || selection == createClass) {
                modelIds.append(pick.key());
                requestedNames.append(selection == copyClass ? unmapped.value(pick.key()) : pick.value().name->text());
            } else {
                selectedMapping.insert(pick.key(), selection);
            }
        }
        const auto classIds = dataset->ensureClasses(requestedNames);
        if (!classIds.isEmpty()) {
            const auto classes = dataset->classes();
            for (int index = 0; index < classIds.size(); ++index) {
                const int id = classIds[index];
                if (category.findData(id) < 0)
                    category.addItem(classes.value(id), id);
                selectedMapping.insert(modelIds[index], id);
            }
        }
        for (auto entry = selectedMapping.cbegin(); entry != selectedMapping.cend(); ++entry)
            modelMapping.insert(entry.key(), entry.value());
        return true;
    }

    void confirmProjectRejection()
    {
        Dataset::ReviewBatch batch;
        qint64 labelCount = 0;
        for (const int imageRow : queueModel.pendingImageRows()) {
            const auto &image = images.at(imageRow);
            auto &pending = batch[image.id];
            for (const auto &box : image.boxes) {
                if (box.origin == "pending")
                    pending.insert(box.suggestionKey, box);
            }
            labelCount += pending.size();
        }
        if (!labelCount)
            return;
        QMessageBox confirm(QMessageBox::Question, "Reject pending labels",
                            "Reject all pending labels in this project?", QMessageBox::Cancel, this);
        confirm.setInformativeText(QString("Pending labels: %L1\nAffected images: %L2").arg(labelCount).arg(batch.size()));
        auto *rejectButton = confirm.addButton("Reject all", QMessageBox::DestructiveRole);
        confirm.setDefaultButton(QMessageBox::Cancel);
        confirm.setEscapeButton(QMessageBox::Cancel);
        confirm.exec();
        if (confirm.clickedButton() != rejectButton)
            return;
        const auto previous = location();
        if (!applyBulkReview(batch, true))
            return;
        undo.append({BulkReview{batch, false}, previous});
        redo.clear();
        refreshQueue(previous.imageRow, previous.selectedBox);
        statusBar()->showMessage(QString("Rejected %L1 pending labels across %L2 images.").arg(labelCount).arg(batch.size()));
    }

    bool applyBulkReview(const Dataset::ReviewBatch &batch, bool rejected)
    {
        bool committed = false;
        runWithProgress(rejected ? "Reject pending labels" : "Restore pending labels",
                        [&](const Dataset::Progress &progress) {
            committed = Dataset(projectPath).setSuggestionsRejected(batch, rejected, progress);
        });
        if (committed) {
            for (auto entry = batch.cbegin(); entry != batch.cend(); ++entry) {
                auto &image = images[sourceRowForId(entry.key())];
                for (auto &box : image.boxes) {
                    if (entry.value().contains(box.suggestionKey))
                        box.origin = rejected ? "rejected" : "pending";
                }
            }
        }
        return committed;
    }

    enum class ReviewAction { Approve, Reject, RejectAllPending };

    void review(ReviewAction decision)
    {
        const int selected = boxList.currentRow();
        if (!current())
            return;
        const bool allPending = decision == ReviewAction::RejectAllPending;
        if (!allPending && (selected < 0 || current()->boxes[selected].origin != "pending"))
            return;
        const auto zoom = canvas.manualZoom();
        change([&](Image &image) {
            if (allPending) {
                for (auto &box : image.boxes) {
                    if (box.origin == "pending")
                        box.origin = "rejected";
                }
            } else if (decision == ReviewAction::Approve) {
                image.boxes[selected].origin = "approved";
                image.empty = false;
            } else {
                image.boxes[selected].origin = "rejected";
            }
        }, true);
        if (!current())
            return;
        for (int index = 0; index < current()->boxes.size(); ++index) {
            if (current()->boxes[index].origin == "pending") {
                boxList.setCurrentRow(index);
                if (zoom)
                    canvas.centerReviewBox(current()->boxes[index].rect, *zoom);
                break;
            }
        }
    }

    void importDataset(const QString &yaml, const QString &path)
    {
        bool imported = false;
        runWithProgress("Import dataset", [&](const Dataset::Progress &progress) {
            imported = Dataset::create(path, yaml, progress);
        });
        if (imported)
            openProject(path);
    }

    void runWithProgress(const QString &title,
                         const std::function<void(const Dataset::Progress &)> &operation)
    {
        QProgressDialog dialog("Preparing…", "Cancel", 0, 0, this);
        dialog.setWindowTitle(title);
        dialog.setWindowModality(Qt::WindowModal);
        dialog.setMinimumDuration(0);
        std::atomic_bool cancelled{false};
        QString error;
        connect(&dialog, &QProgressDialog::canceled, this, [&] { cancelled = true; });

        std::unique_ptr<QThread> worker(QThread::create([&] {
            try {
                QElapsedTimer update;
                update.start();
                operation([&](int count, const QString &stage) {
                    if (count >= 0 && update.elapsed() >= 150) {
                        const auto message = QString("%1… %2 images processed").arg(stage).arg(count);
                        QMetaObject::invokeMethod(&dialog, [&dialog, message] {
                            if (!dialog.wasCanceled())
                                dialog.setLabelText(message);
                        }, Qt::QueuedConnection);
                        update.restart();
                    }
                    return !cancelled;
                });
            } catch (const std::exception &failure) {
                error = QString::fromUtf8(failure.what());
            }
        }));
        QEventLoop loop;
        connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit);
        const bool wasEnabled = centralWidget()->isEnabled();
        centralWidget()->setEnabled(false);
        menu->setEnabled(false);
        busy = true;
        dialog.show();
        worker->start();
        loop.exec();
        worker->wait();
        busy = false;
        dialog.hide();
        menu->setEnabled(true);
        centralWidget()->setEnabled(wasEnabled);
        if (!error.isEmpty())
            throw std::runtime_error(error.toStdString());
    }

    void guarded(const std::function<void()> &callback)
    {
        try {
            callback();
        } catch (const std::exception &error) {
            QMessageBox::critical(this, "YOLO Annotator", QString::fromUtf8(error.what()));
        }
    }

    QAction *action(QMenu *group, const QString &label, const QKeySequence &key, std::function<void()> callback)
    {
        auto *item = group->addAction(label);
        addAction(item);
        item->setShortcut(key);
        connect(item, &QAction::triggered, this, [this, callback] { if (!busy) guarded(callback); });
        return item;
    }

    int row() const
    {
        const auto index = queue.currentIndex();
        return index.isValid() ? index.data(Qt::UserRole).toInt() : -1;
    }

    void stepImage(int delta)
    {
        const auto next = queueModel.index(queue.currentIndex().row() + delta);
        if (next.isValid())
            queue.setCurrentIndex(next);
    }

    void showQueueImage(int selected = -1)
    {
        const auto *image = current();
        const bool visible = canvas.showImage(image ? image->source : QString(), image ? image->size : QSize());
        refresh(selected);
        if (image && !visible)
            statusBar()->showMessage("Image cannot be decoded or its dimensions changed · " + image->source);
    }

    void refreshQueue(int preferred, int selected = -1, bool forceLoad = false, int changed = -1)
    {
        const int previous = row();
        const QSignalBlocker block(queue.selectionModel());
        if (changed < 0)
            queueModel.rebuild(pendingOnly.isChecked());
        else
            queueModel.updateImage(changed);
        queue.setCurrentIndex(queueModel.nearest(preferred));
        if (row() != preferred)
            selected = -1;
        if (forceLoad || previous != row() || !current())
            showQueueImage(selected);
        else
            refresh(selected);
    }

    Image *current() { return row() < 0 || row() >= images.size() ? nullptr : &images[row()]; }

    void refresh(int selected)
    {
        if (dataset)
            saveTimer.start();
        const QSignalBlocker block(&boxList);
        boxList.clear();
        undoAction->setEnabled(!undo.isEmpty());
        redoAction->setEnabled(!redo.isEmpty());
        removeImage->setEnabled(current() != nullptr);
        rejectProject->setEnabled(!queueModel.pendingImageRows().isEmpty());
        const auto count = queueModel.rowCount();
        const QLocale locale;
        queueCount->setText(pendingOnly.isChecked()
            ? QString("%1 / %2").arg(locale.toString(count), locale.toString(queueModel.totalImages()))
            : locale.toString(count));
        queue.viewport()->update();
        if (!current()) {
            imageTitle->setText(!dataset ? "Open a project or import a dataset"
                : queueModel.totalImages() ? "No images with pending labels" : "No images in this dataset");
            imageTitle->setToolTip({});
            pendingLabel->clear();
            rejectAll->setEnabled(false);
            statusBar()->clearMessage();
            updateSelection(-1);
            return;
        }
        imageTitle->setText(QFileInfo(current()->source).fileName());
        imageTitle->setToolTip(current()->relative);
        int pending = 0;
        for (const auto &box : current()->boxes) {
            if (box.origin == "rejected") {
                // Canvas selection and Undo use box indices throughout the current session.
                auto *item = new QListWidgetItem(&boxList);
                item->setHidden(true);
                continue;
            }
            pending += box.origin == "pending";
            const auto name = category.itemText(category.findData(box.category));
            auto *item = new QListWidgetItem(name + "\n" + box.origin, &boxList);
            QPixmap icon(16, 12);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            QPen pen(box.origin == "pending" ? QColor("#a57516") : QColor("#528065"), 2);
            if (box.origin == "pending")
                pen.setStyle(Qt::DashLine);
            painter.setPen(pen);
            painter.drawRect(1, 1, 13, 9);
            painter.end();
            item->setIcon(icon);
        }
        rejectAll->setEnabled(pending > 0);
        pendingLabel->setText(QString("%1 pending in image").arg(pending));
        if (selected >= boxList.count() || (selected >= 0 && boxList.item(selected)->isHidden()))
            selected = -1;
        if (selected < 0 && pendingOnly.isChecked()) {
            const auto &boxes = current()->boxes;
            const auto first = std::find_if(boxes.cbegin(), boxes.cend(),
                                            [](const Box &box) { return box.origin == "pending"; });
            if (first != boxes.cend())
                selected = int(first - boxes.cbegin());
        }
        boxList.setCurrentRow(selected);
        if (selected >= 0)
            category.setCurrentIndex(category.findData(current()->boxes[selected].category));
        updateSelection(selected);
        statusBar()->showMessage(QString("%1 × %2 · source labels %3 · %4 unresolved rows%5")
            .arg(current()->size.width()).arg(current()->size.height()).arg(current()->labelState)
            .arg(current()->issues.size()).arg(current()->empty ? " · marked empty" : ""));
    }

    void applyClass()
    {
        const int selected = boxList.currentRow();
        if (canvas.drawing || !current() || selected < 0 || category.currentIndex() < 0 ||
            current()->boxes[selected].origin == "rejected")
            return;
        const int id = category.currentData().toInt();
        if (current()->boxes[selected].category != id)
            change([&](Image &image) { image.boxes[selected].category = id; });
    }

    struct ViewLocation {
        int imageRow;
        int selectedBox;
        std::optional<Canvas::ViewState> view;
        bool focusReviewBox;
    };
    ViewLocation location(bool focusReviewBox = false) const
    {
        return {row(), boxList.currentRow(), canvas.viewState(), focusReviewBox};
    }

    void saveChange(const Image &before, const Image &after)
    {
        if (before.removed != after.removed)
            dataset->setImageRemoved(after.id, after.removed);
        else
            dataset->save(after);
    }

    void change(const std::function<void(Image &)> &edit, bool focusReviewBox = false,
                std::optional<int> selectedAfter = {})
    {
        const auto previous = location(focusReviewBox);
        auto updated = *current();
        edit(updated);
        saveChange(*current(), updated);
        const bool membershipChanged = current()->removed != updated.removed;
        undo.append({*current(), previous});
        redo.clear();
        *current() = std::move(updated);
        refreshQueue(previous.imageRow, selectedAfter.value_or(previous.selectedBox), false,
                     membershipChanged ? -1 : previous.imageRow);
    }

    struct BulkReview {
        Dataset::ReviewBatch batch;
        bool rejected;
    };
    struct HistoryEntry {
        std::variant<Image, BulkReview> state;
        ViewLocation location;
    };
    using History = QVector<HistoryEntry>;
    void restore(History &from, History &to)
    {
        if (from.isEmpty())
            return;
        const auto entry = from.last();
        const auto previous = location();
        int changedRow = -1;
        if (const auto *prior = std::get_if<Image>(&entry.state)) {
            const int imageRow = sourceRowForId(prior->id);
            auto &image = images[imageRow];
            saveChange(image, *prior);
            to.append({image, previous});
            if (image.removed == prior->removed)
                changedRow = imageRow;
            image = *prior;
        } else {
            const auto &bulk = std::get<BulkReview>(entry.state);
            if (!applyBulkReview(bulk.batch, bulk.rejected))
                return;
            to.append({BulkReview{bulk.batch, !bulk.rejected}, previous});
        }
        from.removeLast();
        const auto &where = entry.location;
        refreshQueue(where.imageRow, where.selectedBox, false, changedRow);
        if (current() && row() == where.imageRow) {
            canvas.restoreView(where.view);
            if (where.focusReviewBox && where.view && where.selectedBox >= 0 && boxList.currentRow() == where.selectedBox) {
                const auto &box = current()->boxes[where.selectedBox];
                if (!canvas.viewport()->rect().contains(canvas.mapFromScene(box.rect.center())))
                    canvas.centerReviewBox(box.rect, where.view->zoom);
            }
        }
    }

    bool busy = false;
    QSettings settings{"YoloAnnotator", "YoloAnnotator"};
    QTimer saveTimer;
    QString positionKey;
    std::optional<QVariantMap> scrollToRestore;
    QString projectPath;
    QString checkpoint;
    QString python;
    QMap<int, int> modelMapping;
    std::unique_ptr<Dataset> dataset;
    QVector<Image> images;
    History undo;
    History redo;
    ImageQueueModel queueModel{images};
    QListView queue;
    QCheckBox pendingOnly{"Pending only"};
    Canvas canvas;
    QListWidget boxList;
    QComboBox category;
    QMenuBar *menu;
    QLabel *queueCount;
    QLabel *imageTitle;
    QLabel *projectName;
    QLabel *pendingLabel;
    QAction *approve;
    QAction *reject;
    QAction *rejectAll;
    QAction *rejectProject;
    QAction *removeImage;
    QAction *deleteBox;
    QAction *chooseModelAction;
    QAction *drawTool;
    QAction *panTool;
    QAction *selectTool;
    QAction *undoAction;
    QAction *redoAction;
};

void Window::buildWorkbench()
{
    auto *shell = new QWidget;
    shell->setObjectName("workbench");
    auto *outer = new QVBoxLayout(shell);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *header = new QWidget;
    header->setObjectName("header");
    auto *top = new QHBoxLayout(header);
    top->setContentsMargins(15, 7, 10, 7);
    auto *mark = new QLabel(QStringLiteral("▣"));
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedSize(29, 29);
    mark->setObjectName("mark");
    top->addWidget(mark);
    auto *brand = new QLabel("YOLO Annotator");
    brand->setObjectName("brand");
    top->addWidget(brand);
    top->addSpacing(8);
    top->addWidget(new QLabel("Workbench"));
    top->addStretch();
    auto *modelButton = new QToolButton;
    modelButton->setObjectName("autolabelModel");
    modelButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    modelButton->setDefaultAction(chooseModelAction);
    updateModelIndicator();
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive)
            updateModelIndicator();
    });
    top->addWidget(modelButton);
    top->addWidget(menu);
    outer->addWidget(header);

    auto *split = new QSplitter;
    split->setChildrenCollapsible(false);
    split->setHandleWidth(2);
    outer->addWidget(split, 1);
    auto heading = [](const QString &text) {
        auto *label = new QLabel(text);
        label->setObjectName("sectionTitle");
        return label;
    };
    auto toolButton = [](QAction *action, const QString &text) {
        auto *button = new QToolButton;
        action->setIconText(text);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setText(text);
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    auto *library = new QWidget;
    auto *left = new QVBoxLayout(library);
    left->setContentsMargins(9, 13, 9, 8);
    auto *queueHeader = new QHBoxLayout;
    queueHeader->addWidget(heading("IMAGE QUEUE"));
    queueHeader->addStretch();
    queueCount = new QLabel;
    queueCount->setAccessibleName("Visible image count");
    queueCount->setToolTip("Images shown in the queue. When filtered, the second number is the project total.");
    queueHeader->addWidget(queueCount);
    left->addLayout(queueHeader);
    pendingOnly.setToolTip("Show images with at least one pending model suggestion.");
    left->addWidget(&pendingOnly);
    queue.setModel(&queueModel);
    queue.setItemDelegate(new QueueDelegate(queue, images));
    queue.setUniformItemSizes(true);
    queue.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    queue.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    queue.setMouseTracking(true);
    queue.setObjectName("imageQueue");
    left->addWidget(&queue, 1);
    auto *rejectProjectButton = toolButton(rejectProject, rejectProject->text());
    rejectProjectButton->setObjectName("rejectProjectPending");
    rejectProjectButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    left->addWidget(rejectProjectButton);
    auto *removeButton = toolButton(removeImage, removeImage->text());
    removeButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    left->addWidget(removeButton);
    split->addWidget(library);

    auto *stage = new QWidget;
    stage->setObjectName("canvasStage");
    auto *center = new QVBoxLayout(stage);
    center->setContentsMargins(0, 0, 0, 0);
    center->setSpacing(0);
    auto *info = new QHBoxLayout;
    info->setContentsMargins(12, 5, 8, 5);
    imageTitle = new QLabel;
    imageTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    info->addWidget(imageTitle, 1);
    auto *fit = new QPushButton("Fit");
    connect(fit, &QPushButton::clicked, this, [this] { canvas.fit(); });
    info->addWidget(fit);
    center->addLayout(info);
    canvas.setToolTip("Drag a box to move it or a corner to resize. Middle-drag to pan. Double-click to fit the image.");
    center->addWidget(&canvas, 1);
    auto *tools = new QHBoxLayout;
    tools->setContentsMargins(9, 7, 9, 7);
    tools->setSpacing(4);
    for (auto *tool : {selectTool, drawTool, panTool})
        tools->addWidget(toolButton(tool, tool == drawTool ? QString("Draw") : tool->text()));
    tools->addStretch();
    center->addLayout(tools);
    auto *legend = new QLabel("<span style='color:#ffd465'>┄</span> Pending"
                              "&nbsp;&nbsp;&nbsp;<span style='color:#a2efb0'>━</span> Annotation");
    legend->setContentsMargins(13, 1, 8, 8);
    center->addWidget(legend);
    split->addWidget(stage);

    auto *panel = new QWidget;
    panel->setObjectName("inspector");
    auto *right = new QVBoxLayout(panel);
    right->setContentsMargins(13, 13, 13, 13);
    right->setSpacing(9);
    right->addWidget(heading("INSPECTOR"));
    auto *boxes = new QLabel("Image boxes");
    boxes->setObjectName("boxHeading");
    right->addWidget(boxes);
    boxList.setObjectName("boxList");
    boxList.setToolTip("Double-click a box to zoom to it in the image.");
    right->addWidget(&boxList, 1);
    auto *classLabel = new QLabel("Selected class");
    classLabel->setBuddy(&category);
    right->addWidget(classLabel);
    category.setMinimumContentsLength(9);
    category.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    category.setToolTip("Change the selected box class, or choose the class for a new box.");
    right->addWidget(&category);
    auto *decisions = new QHBoxLayout;
    for (auto *decision : {approve, reject}) {
        auto *button = toolButton(decision, decision == approve ? "Approve  Y" : "Reject  N");
        button->setObjectName(decision == approve ? "approve" : "reject");
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        decisions->addWidget(button);
    }
    right->addLayout(decisions);
    auto *rejectAllButton = toolButton(rejectAll, "Reject pending on this image");
    rejectAllButton->setObjectName("rejectAllPending");
    rejectAllButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    right->addWidget(rejectAllButton);
    auto *editButtons = new QHBoxLayout;
    auto *deleteButton = toolButton(deleteBox, "Delete box");
    deleteButton->setObjectName("deleteBox");
    deleteButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    editButtons->addWidget(deleteButton);
    auto *undoButton = toolButton(undoAction, "Undo");
    undoButton->setObjectName("undo");
    undoButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    editButtons->addWidget(undoButton);
    right->addLayout(editButtons);
    split->addWidget(panel);
    for (int i = 0; i < 3; ++i)
        split->setStretchFactor(i, i == 1 ? 1 : 0);
    split->setSizes({220, 798, 232});
    setCentralWidget(shell);
    projectName = new QLabel("No project open");
    pendingLabel = new QLabel;
    statusBar()->addPermanentWidget(projectName);
    statusBar()->addPermanentWidget(pendingLabel);
    setStyleSheet(R"(
        #workbench, QStatusBar { background: #f6f7f3; color: #26382c; }
        #workbench QLabel, #workbench QCheckBox, QStatusBar QLabel { color: #26382c; }
        #header, #inspector { background: #ffffff; }
        #header { border-bottom: 1px solid #d5dcd5; }
        #brand, #boxHeading { font-weight: bold; }
        #boxHeading { font-size: 18px; }
        #workbench #mark { color: #233720; background: #c3ef8c; font-size: 19px; border-radius: 6px; }
        #sectionTitle { color: #546459; font-size: 11px; font-weight: bold; }
        QSplitter::handle { background: #d5dcd5; }
        #imageQueue, #boxList { background: transparent; color: #26382c; border: none; outline: none; }
        #boxList::item { padding: 5px 3px; }
        #boxList::item:selected { background: #e1eedc; color: #215d41; border-radius: 4px; }
        QMenuBar, QMenuBar::item { background: #ffffff; color: #26382c; }
        QMenuBar::item { padding: 5px 9px; }
        QMenuBar::item:selected { background: #e1eedc; }
        #canvasStage { background: #202924; }
        #canvasStage QLabel { color: #d2dbd3; }
        #canvasStage QToolButton, #canvasStage QPushButton { padding: 5px 9px; color: #eef4ef; background: #35423a; border: none; border-radius: 4px; }
        #canvasStage QToolButton:checked { color: #1d3322; background: #c4dfa7; }
        #inspector QToolButton { padding: 7px 5px; border: 1px solid #cbd5cd; border-radius: 5px; }
        #approve { background: #c3ef8c; color: #22351c; }
        #reject, #rejectAllPending, #undo { background: #ffffff; color: #27382e; }
        #inspector QToolButton:disabled { background: #f0f2ed; color: #68746c; }
    )");
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    try {
        const auto args = app.arguments();
        if (args.size() == 4 && args[1] == "--import") {
            Dataset::create(args[3], args[2]);
            return 0;
        }
        if (args.size() == 4 && args[1] == "--export") {
            if (!QFileInfo(args[2]).isFile())
                throw std::runtime_error("Project database does not exist.");
            qInfo("%s", qPrintable(Dataset(args[2]).exportTo(args[3])));
            return 0;
        }
        Window window;
        if (args.size() == 2)
            window.openProject(args[1]);
        window.show();
        return app.exec();
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
