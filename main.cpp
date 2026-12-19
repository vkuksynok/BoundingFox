#include "editor.h"
#include "batch_prediction.h"
#include "box_cards.h"
#include "class_editor.h"
#include "quick_classes.h"
#include "dataset.h"
#include "i18n.h"
#include "project_tools.h"
#include "theme.h"
#include <QActionGroup>
#include <QDesktopServices>
#include <QStyleHints>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include "workbench_queue.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCloseEvent>
#include <QCursor>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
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
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProgressDialog>
#include <QSignalBlocker>
#include <QSplitter>
#include <QSpinBox>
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
        viewport()->setMouseTracking(true);
    }

    bool showImage(const Image *image)
    {
        endMiddlePan();
        graphics.clear();
        preview = nullptr;
        rectangles.clear();
        handles.clear();
        frame = {};
        if (!image) {
            setSceneRect({});
            graphics.setSceneRect({});
            return false;
        }
        const auto pixmap = QPixmap::fromImage(checkedImage(*image));
        const bool valid = !pixmap.isNull();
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

    void showBoxes(const QVector<::Box> &boxes, int selected, const QString &name, const QMap<int, QColor> &colors,
                   const QSet<int> &hidden)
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
            // Hidden boxes and classes are neither drawn nor clickable. A box selected in the list stays visible.
            if (boxes[index].origin == "rejected"
                || (index != selected && (boxes[index].hidden || hidden.contains(boxes[index].category)))) {
                rectangles.append(nullptr);
                continue;
            }
            const bool pending = boxes[index].origin == "pending";
            const auto color = colors.value(boxes[index].category, defaultClassColor(boxes[index].category));
            QPen pen(color);
            if (pending)
                pen.setStyle(Qt::DashLine);
            pen.setWidth(index == selected ? 3 : 2);
            pen.setCosmetic(true);
            auto fill = color;
            fill.setAlpha(index == selected ? 46 : pending ? 0 : 18);
            auto *rectangle = graphics.addRect(boxes[index].rect, pen, fill);
            rectangle->setZValue(index == selected ? 2 : 1);
            rectangle->setData(LockedData, boxes[index].isLocked());
            if (pending) {
                // White under the dashes makes suggestions stand out from annotations of the same class.
                auto *under = new QGraphicsRectItem(boxes[index].rect, rectangle);
                QPen gap(QColor(255, 255, 255, 220), pen.widthF());
                gap.setCosmetic(true);
                under->setPen(gap);
                under->setFlag(QGraphicsItem::ItemStacksBehindParent);
            }
            rectangles.append(rectangle);
        }
        if (selected >= 0 && selected < rectangles.size() && rectangles[selected]) {
            const auto color = colors.value(boxes[selected].category, defaultClassColor(boxes[selected].category));
            auto *tag = new QGraphicsRectItem(rectangles[selected]);
            tag->setPen(Qt::NoPen);
            tag->setBrush(color);
            tag->setFlag(QGraphicsItem::ItemIgnoresTransformations);
            tag->setPos(boxes[selected].rect.topLeft());
            auto *text = new QGraphicsSimpleTextItem(name, tag);
            text->setBrush(textOn(color));
            text->setPos(4, 1);
            tag->setRect(text->boundingRect().adjusted(0, 0, 8, 2));
            if (boxes[selected].isLocked())
                return;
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
        viewport()->update();
    }

    bool drawing = false;
    bool panning = false;
    int selected = -1;
    std::function<void(int)> select;
    std::function<void(int, QRectF)> commit;

protected:
    void drawForeground(QPainter *painter, const QRectF &exposed) override
    {
        QGraphicsView::drawForeground(painter, exposed);
        if (!drawing || middlePan || !cursorPosition || frame.isEmpty())
            return;

        // Map the image edges to the viewport once. Mapping the cursor to the scene
        // and back can put a one-pixel line on the wrong side of a rounding boundary.
        const auto point = *cursorPosition;
        const auto bounds = viewportTransform().mapRect(frame).intersected(QRectF(viewport()->rect()));
        if (!bounds.contains(point))
            return;
        const QLineF guides[] = {
            {bounds.left(), point.y(), bounds.right(), point.y()},
            {point.x(), bounds.top(), point.x(), bounds.bottom()}
        };
        painter->save();
        painter->resetTransform();
        painter->setClipRect(bounds, Qt::IntersectClip);
        painter->setRenderHint(QPainter::Antialiasing, false);
        // A thin light line on a translucent dark outline stays visible on both backgrounds.
        QPen pen(QColor(0, 0, 0, 120), 3, Qt::SolidLine, Qt::FlatCap);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawLines(guides, 2);
        pen.setWidth(1);
        pen.setColor(QColor(151, 240, 255, 235));
        painter->setPen(pen);
        painter->drawLines(guides, 2);
        painter->restore();
    }

    void scrollContentsBy(int dx, int dy) override
    {
        QGraphicsView::scrollContentsBy(dx, dy);
        // Scrolling can copy old pixels, but the guides stay under the pointer.
        if (drawing && cursorPosition && !middlePan)
            viewport()->update();
    }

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
        switch (event->type()) {
        case QEvent::Enter:
            trackCursor(viewport()->mapFromGlobal(QCursor::pos()));
            break;
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
            trackCursor(mousePosition(static_cast<QMouseEvent *>(event)));
            break;
        case QEvent::Leave:
        case QEvent::Hide:
            trackCursor(std::nullopt);
            break;
        default:
            break;
        }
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
        const auto point = scenePoint(mousePosition(event));
        if (event->button() != Qt::LeftButton || frame.isEmpty() || panning) {
            QGraphicsView::mousePressEvent(event);
            return;
        }
        if (drawing && frame.contains(point)) {
            start(point, QRectF(point, point), -1);
            return;
        }
        if (selected >= 0 && selected < rectangles.size() && rectangles[selected]
            && !rectangles[selected]->data(LockedData).toBool()) {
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
                const bool locked = rectangles[i]->data(LockedData).toBool();
                select(i);
                if (!locked)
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
        const auto point = scenePoint(mousePosition(event));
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
    static QPointF mousePosition(const QMouseEvent *event)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return event->position();
#else
        return event->localPos();
#endif
    }

    QPointF scenePoint(const QPointF &position) const
    {
        // mapToScene(QPoint) would round the pointer to whole logical pixels on high-DPI screens.
        return viewportTransform().inverted().map(position);
    }

    void trackCursor(std::optional<QPointF> position)
    {
        if (cursorPosition == position)
            return;
        if (drawing && !middlePan && !frame.isEmpty()) {
            // Only repaint the old and new guide strips during ordinary mouse motion.
            for (const auto &p : {cursorPosition, position}) {
                if (!p)
                    continue;
                viewport()->update(qRound(p->x()) - 2, 0, 5, viewport()->height());
                viewport()->update(0, qRound(p->y()) - 2, viewport()->width(), 5);
            }
        }
        cursorPosition = position;
    }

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
    static constexpr int LockedData = 0;
    std::optional<QPointF> cursorPosition;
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

// Check boxes on the Labels tab drawn in theme colors. Fusion's dark indicator is nearly invisible.
class VisibilityDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        if (!(item.features & QStyleOptionViewItem::HasCheckIndicator))
            return;
        const auto *style = item.widget ? item.widget->style() : QApplication::style();
        const QRect area = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &item, item.widget);
        const int side = qMin(area.width(), area.height()) + 2;
        QRectF box(0, 0, side, side);
        box.moveCenter(QRectF(area).center());
        const auto &theme = Theme::colors();
        const bool checked = item.checkState == Qt::Checked;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(checked ? theme.link : theme.muted, 1.5));
        painter->setBrush(checked ? theme.accent : theme.panel);
        painter->drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        if (checked) {
            painter->setPen(QPen(theme.accentText, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF mark[] = { { box.left() + side * 0.25, box.top() + side * 0.52 },
                                     { box.left() + side * 0.43, box.top() + side * 0.70 },
                                     { box.left() + side * 0.76, box.top() + side * 0.32 } };
            painter->drawPolyline(mark, 3);
        }
        painter->restore();
    }
};

// Project path in the status bar. Long paths are shortened in the middle, and a click opens the folder.
class PathLabel final : public QLabel {
public:
    PathLabel()
    {
        setObjectName("projectPath");
        setMinimumWidth(80);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    }

    void setPath(const QString &file, const QString &placeholder)
    {
        path = file;
        empty = placeholder;
        setCursor(path.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        setToolTip(path.isEmpty() ? QString()
                                  : QDir::toNativeSeparators(path) + "\n" + tx("Click to open the project folder"));
        setAccessibleName(path.isEmpty() ? placeholder : tx("Project path: %1").arg(QDir::toNativeSeparators(path)));
        updateGeometry();
        update();
    }

    QSize sizeHint() const override
    {
        // Leave most of the status bar to the image details on its left.
        const int limit = parentWidget() ? qMax(160, parentWidget()->width() * 3 / 10) : 520;
        const auto text = path.isEmpty() ? empty : QDir::toNativeSeparators(path);
        return { qMin(fontMetrics().horizontalAdvance(text) + 8, limit), QLabel::sizeHint().height() };
    }

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
            update();
        if (event->type() == QEvent::ParentAboutToChange && parentWidget())
            parentWidget()->removeEventFilter(this);
        if (event->type() == QEvent::ParentChange && parentWidget())
            parentWidget()->installEventFilter(this);
        return QLabel::event(event);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // The width limit follows the status bar.
        if (watched == parentWidget() && event->type() == QEvent::Resize)
            updateGeometry();
        return QLabel::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const bool link = underMouse() && !path.isEmpty();
        auto font = painter.font();
        font.setUnderline(link);
        painter.setFont(font);
        painter.setPen(link ? Theme::colors().link : palette().color(foregroundRole()));
        const auto text = path.isEmpty() ? empty : QDir::toNativeSeparators(path);
        painter.drawText(rect().adjusted(4, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         fontMetrics().elidedText(text, Qt::ElideMiddle, width() - 8));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && !path.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
        QLabel::mousePressEvent(event);
    }

private:
    QString path;
    QString empty;
};

class Window : public QMainWindow {
public:
    Window()
    {
        setWindowTitle("BoundingFox");
        if (!settings.contains("migrated")) {
            QSettings legacy("YoloAnnotator", "YoloAnnotator");
            for (const auto &key : legacy.allKeys())
                if (!settings.contains(key))
                    settings.setValue(key, legacy.value(key));
            settings.setValue("migrated", true);
        }
        checkpoint = settings.value("checkpoint").toString();
        python = settings.value("python").toString();
        resize(1250, 800);
        menu = new QMenuBar;
        menu->setNativeMenuBar(false);
        menu->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        auto *projectMenu = addMenu(menu, "Project");
        auto *editMenu = addMenu(menu, "Edit");
        auto *classesMenu = addMenu(menu, "Classes");
        addClassAction = action(classesMenu, "Add Class…", QKeySequence("Ctrl+Shift+N"), [this] { editClasses(true); });
        addClassAction->setAutoRepeat(false);
        tip(addClassAction, "Add a project class and draw new boxes with it (Ctrl+Shift+N)");
        manageClassesAction = action(classesMenu, "Manage Classes…", {}, [this] { editClasses(false); });
        tip(manageClassesAction, "View counts, colors, rename, merge or delete project classes");
        customizeClassesAction = action(classesMenu, "Customize Quick Classes…", {}, [this] { quickClasses->configure(); });
        tip(customizeClassesAction, "Choose up to four classes for keys 1–4");
        auto *modelMenu = addMenu(menu, "Model");
        auto *viewMenu = addMenu(menu, "View");
        buildViewMenu(viewMenu);
        action(projectMenu, "Import Dataset", QKeySequence("Ctrl+I"), [this] {
            const auto yaml = QFileDialog::getOpenFileName(this, tx("Open dataset YAML"), { }, tx("YAML (*.yaml *.yml)"));
            if (yaml.isEmpty())
                return;
            QFileDialog dialog(this, tx("Create project database"), QFileInfo(yaml).absolutePath());
            dialog.setAcceptMode(QFileDialog::AcceptSave);
            dialog.setFileMode(QFileDialog::AnyFile);
            dialog.setNameFilters({ tx("All files (*)"), tx("SQLite databases (*.sqlite *.sqlite3 *.db *.sql)") });
            dialog.setDefaultSuffix("sqlite");
            dialog.setOption(QFileDialog::DontConfirmOverwrite);
            if (dialog.exec() == QDialog::Accepted)
                importDataset(yaml, dialog.selectedFiles().constFirst());
        });
        action(projectMenu, "Import Video && Autolabel…", { }, [this] { importVideo(); });
        addVideoAction = action(projectMenu, "Add Video to Project…", {}, [this] { importVideo(true); });
        tip(addVideoAction, "Add another recording without changing existing frames or boxes");
        action(projectMenu, "Open Project", QKeySequence::Open, [this] {
            const auto path = QFileDialog::getOpenFileName(this, tx("Open project database"), {},
                                                           tx("SQLite databases (*.sqlite *.sqlite3 *.db *.sql);;All files (*)"));
            if (!path.isEmpty())
                openProject(path);
        });
        auto *recent = addMenu(projectMenu, "Open Recent");
        connect(recent, &QMenu::aboutToShow, this, [this, recent] {
            recent->clear();
            const auto paths = settings.value("recentProjects").toStringList();
            if (paths.isEmpty())
                recent->addAction(tx("No recent projects"))->setEnabled(false);
            for (const auto &path : paths) {
                auto *entry = recent->addAction(QString(path).replace('&', "&&"));
                entry->setEnabled(QFileInfo(path).isFile());
                connect(entry, &QAction::triggered, this,
                        [this, path] { guarded([this, path] { openProject(path); }); });
            }
        });
        action(projectMenu, "Dataset overview…", { }, [this] {
            if (dataset)
                showStatistics(this, *dataset, images);
        });
        action(projectMenu, "Find duplicate images…", { }, [this] { scanDuplicates(); });
        action(projectMenu, "Nearby video frames…", { }, [this] { nearbyFrames(); });
        action(projectMenu, "Restore removed images…", { }, [this] { restoreRemoved(); });
        action(projectMenu, "Relink image folder…", { }, [this] { relink(); });
        action(projectMenu, "Export", QKeySequence("Ctrl+E"), [this] {
            if (!dataset)
                return;
            const auto request = chooseExport(this, *dataset, python);
            if (!request)
                return;
            QString summary;
            runWithProgress(tx("Export dataset"), [&](const Dataset::Progress &progress) {
                summary = Dataset(projectPath).exportTo(request->destination, progress, request->options);
            });
            if (!summary.isNull())
                QMessageBox::information(this, tx("Export complete"), summary);
        });
        action(modelMenu, "Autolabel Image", QKeySequence("Ctrl+L"), [this] { autolabel(Scope::Current); });
        action(modelMenu, "Autolabel All Images", {}, [this] { autolabel(Scope::All); });
        action(modelMenu, "Autolabel filtered queue…", {}, [this] { autolabel(Scope::Queue); });
        action(modelMenu, "Resume unfinished images…", {}, [this] { autolabel(Scope::Resume); });
        action(modelMenu, "Edit class mapping…", {}, [this] { autolabel(Scope::Map); });
        chooseModelAction = action(modelMenu, "Choose .pt Model", {}, [this] { chooseModel(); });
        approve = action(editMenu, "Approve Box", QKeySequence("Y"), [this] { review(ReviewAction::Approve); });
        reject = action(editMenu, "Reject Box", QKeySequence("N"), [this] { review(ReviewAction::Reject); });
        rejectAll = action(editMenu, "Reject all pending", {}, [this] { review(ReviewAction::RejectAllPending); });
        tip(rejectAll, "Reject all pending suggestions on the current image.");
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
        deleteBox = action(editMenu, "Delete Box", QKeySequence(Qt::Key_Delete), [this] { deleteSelectedBox(); });
        deleteBox->setAutoRepeat(false);
        tip(deleteBox, "Delete the selected box (Del)");
        approve->setAutoRepeat(false);
        reject->setAutoRepeat(false);
        markEmpty = action(editMenu, "Mark Empty", QKeySequence("E"), [this] {
            if (current() && std::none_of(current()->boxes.begin(), current()->boxes.end(), [](const ::Box &box) {
                    return box.origin != "rejected";
                }))
                change([](Image &image) { image.empty = image.reviewed = true; });
        });
        markEmpty->setAutoRepeat(false);
        removeImage = action(editMenu, "Remove image from dataset", { }, [this] {
            if (!current())
                return;
            const auto name = current()->relative;
            change([](Image &image) { image.removed = true; });
            statusBar()->showMessage(tx("Removed %1 from the dataset. Undo restores it.").arg(name));
        });
        tip(removeImage, "Exclude this image from the project and future exports. Undo restores it.");
        action(editMenu, "Label Issues", { }, [this] { resolveIssues(); });
        reviewed = action(editMenu, "Toggle reviewed", QKeySequence("R"), [this] {
            if (!current())
                return;
            if (!current()->reviewed
                && (!current()->issues.isEmpty() || queueModel.pendingImageRows().contains(row())
                    || ImageQueueModel::isUnlabeled(*current()))) {
                QMessageBox::information(this, tx("Review image"),
                                         tx("Resolve pending boxes and label issues first. "
                                            "Draw any missing objects or press E to confirm an empty image."));
                return;
            }
            if (!current()->reviewed
                && std::any_of(current()->boxes.cbegin(), current()->boxes.cend(), [this](const ::Box &box) {
                       return box.origin != "rejected" && isHidden(box);
                   })
                && QMessageBox::question(this, tx("Hidden boxes"),
                                         tx("Some boxes on this image are hidden. Mark the image reviewed anyway?"),
                                         QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                       != QMessageBox::Yes) {
                reviewed->setChecked(false);
                return;
            }
            change([](Image &image) { image.reviewed = !image.reviewed; });
        });
        reviewed->setAutoRepeat(false);
        reviewed->setCheckable(true);
        connect(reviewed, &QAction::triggered, this, [this] { reviewed->setChecked(current() && current()->reviewed); });
        undoAction = action(editMenu, "Undo", QKeySequence::Undo, [this] { restore(undo, redo); });
        tip(undoAction, "Undo the last edit (Ctrl+Z)");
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
        connect(queue.selectionModel(), &QItemSelectionModel::currentChanged, this,
                [this](const QModelIndex &, const QModelIndex &previous) {
                    if (previous.isValid() && filter() == ImageQueueModel::Unlabeled) {
                        const int oldRow = previous.data(Qt::UserRole).toInt();
                        if (oldRow >= 0 && !ImageQueueModel::isUnlabeled(images[oldRow]))
                            queueModel.updateImage(oldRow);
                    }
                    showQueueImage();
                });
        connect(&queueFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
            confidenceLimit.setVisible(filter() == ImageQueueModel::LowConfidence);
            refreshQueue(row());
        });
        connect(&videoFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
            queueModel.selectedVideo = videoFilter.currentData().toInt();
            refreshQueue(-1);
        });
        connect(&confidenceLimit, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
            queueModel.confidenceLimit = value;
            refreshQueue(row());
        });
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
        boxList.act = [this](int index, BoxCards::Action action) { cardAction(index, action); };
        boxList.setClass = [this](int index, int id) {
            editFromCard(index, [this, id] { setSelectedClass(id); });
        };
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
                        if (!replacement.isEmpty())
                            image.issues.removeOne(replacement);
                    } else {
                        image.boxes[index].rect = rect;
                    }
                }, false, selectedAfter);
                replacement.clear();
                // A new box of a hidden class would vanish as soon as it is deselected.
                const int drawn = category.currentData().toInt();
                if (index < 0 && hiddenClasses.contains(drawn)) {
                    auto hidden = hiddenClasses;
                    hidden.remove(drawn);
                    setClassesVisible(hidden);
                    statusBar()->showMessage(
                        tx("%1 is visible again: a new box was drawn with this class.").arg(category.currentText()));
                }
            });
        };
    }

    void openProject(const QString &path)
    {
        auto project = std::make_unique<Dataset>(path);
        auto loaded = project->images(true, true);
        const auto classes = project->classes();

        savePosition();
        projectPath = QFileInfo(path).canonicalFilePath();
        positionKey = "queuePositions/" + QString::fromLatin1(QUrl::toPercentEncoding(projectPath));
        const auto saved = settings.value(positionKey).toMap();
        dataset = std::move(project);
        images = std::move(loaded);
        queueModel.duplicateIds.clear();
        queueModel.confidenceLimit = saved.value("confidenceLimit",0.5).toDouble();
        {
            const QSignalBlocker block(&confidenceLimit);
            confidenceLimit.setValue(queueModel.confidenceLimit);
        }
        undo.clear();
        redo.clear();
        hiddenClasses.clear();
        populateClasses(classes);
        queueModel.collapsed.clear();
        for (const auto &id : saved.value("collapsedVideos").toStringList())
            queueModel.collapsed.insert(id.toInt());
        updateVideoFilter(saved.value("selectedVideo", -1).toInt());
        {
            const QSignalBlocker block(&queueFilter);
            const int legacy = saved.value("pendingOnly").toBool() ? ImageQueueModel::Pending : ImageQueueModel::All;
            const int selected = saved.value("filter", legacy).toInt();
            queueFilter.setCurrentIndex(selected >= 0 && selected < ImageQueueModel::Duplicates ? selected : 0);
            confidenceLimit.setVisible(filter() == ImageQueueModel::LowConfidence);
        }
        refreshQueue(sourceRowForId(saved.value("imageId").toInt()), -1, true);
        scrollToRestore = saved;
        if (isVisible())
            restoreScroll();

        setWindowTitle(QFileInfo(path).fileName() + " — BoundingFox");
        projectName->setPath(projectPath, tx("No project open"));
        modelMapping.clear();
        mappingDigest.clear();
        auto paths = settings.value("recentProjects").toStringList();
        paths.removeAll(projectPath);
        paths.prepend(projectPath);
        settings.setValue("recentProjects", QStringList(paths.mid(0, 10)));
        settings.sync();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::MouseButtonPress && object == queue.viewport()) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const auto item = queue.indexAt(mouse->pos());
            const auto header = item.data(ImageQueueModel::HeaderVideo);
            if (header.isValid() && mouse->button() == Qt::LeftButton) {
                const int id = header.toInt();
                if (!queueModel.collapsed.remove(id))
                    queueModel.collapsed.insert(id);
                refreshQueue(row(), boxList.currentRow());
                return true;
            }
        }
        return QMainWindow::eventFilter(object, event);
    }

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

    void changeEvent(QEvent *event) override
    {
        QMainWindow::changeEvent(event);
        if (event->type() == QEvent::LanguageChange)
            retranslate();
    }

private:
    void updateVideoFilter(int selected)
    {
        const QSignalBlocker block(&videoFilter);
        videoFilter.clear();
        videoFilter.addItem(tx("All videos"), -1);
        queueModel.groupNames.clear();
        const auto sources = dataset->videos();
        if (!sources.isEmpty()
            && std::any_of(images.cbegin(), images.cend(), [](const Image &image) { return image.videoId == 0; })) {
            queueModel.groupNames.insert(0, tx("Other images"));
            videoFilter.addItem(tx("Other images"), 0);
        }
        for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
            const auto label = QString("%1 · %2").arg(it.key()).arg(QFileInfo(it.value().path).fileName());
            queueModel.groupNames.insert(it.key(), label);
            videoFilter.addItem(label, it.key());
            videoFilter.setItemData(videoFilter.count() - 1, it.value().path, Qt::ToolTipRole);
        }
        videoFilter.setCurrentIndex(qMax(0, videoFilter.findData(selected)));
        queueModel.selectedVideo = videoFilter.currentData().toInt();
        videoFilter.setVisible(!sources.isEmpty());
    }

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
        position.insert("filter", queueFilter.currentIndex());
        position.insert("selectedVideo", queueModel.selectedVideo);
        QStringList collapsed;
        for (const int video : queueModel.collapsed)
            collapsed.append(QString::number(video));
        position.insert("collapsedVideos", collapsed);
        position.insert("confidenceLimit", queueModel.confidenceLimit);
        if (current())
            position.insert("imageId", current()->id);
        const auto top = queue.indexAt(QPoint(1, 0));
        if (top.isValid() && top.data(Qt::UserRole).toInt() >= 0) {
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
        if (active != drawTool)
            replacement.clear();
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
        deleteBox->setEnabled(box && box->origin != "rejected" && !box->isLocked());
        canvas.selected = selected;
        if (current()) {
            const QString name = selected < 0 ? QString() :
                category.itemText(category.findData(current()->boxes[selected].category));
            canvas.showBoxes(current()->boxes, selected, name, classColors, hiddenClasses);
        }
    }

    void updateModelIndicator()
    {
        const QString path = QDir::toNativeSeparators(checkpoint);
        if (path.isEmpty()) {
            chooseModelAction->setIconText(tx("No autolabel model selected"));
            chooseModelAction->setToolTip(tx("Choose a local .pt model for autolabeling"));
            return;
        }
        const auto shortPath = fontMetrics().elidedText(path, Qt::ElideLeft, 320);
        const auto prefix = QFileInfo(checkpoint).isFile() ? tx("Autolabel model") : tx("Missing autolabel model");
        chooseModelAction->setIconText(prefix + " · " + QString(shortPath).replace('&', "&&"));
        chooseModelAction->setToolTip(path + "\n" + tx("Click to choose another .pt model"));
    }

    bool chooseModel()
    {
        const auto chosen = QFileDialog::getOpenFileName(this, tx("Choose local YOLO checkpoint"),
            settings.value("checkpoint").toString(), tx("YOLO checkpoint (*.pt)"));
        if (chosen.isEmpty())
            return false;
        const auto trainingPython = QDir::home().filePath("src/pt_install/pytorch_env/bin/python");
        auto fallback = QFileInfo(trainingPython).isExecutable()
            ? trainingPython : QStandardPaths::findExecutable("python3");
#ifdef Q_OS_WIN
        if (const auto executable = QStandardPaths::findExecutable("python"); !executable.isEmpty())
            fallback = executable;
#endif
        bool ok = false;
        const auto interpreter = QInputDialog::getText(this, tx("Python environment"),
            tx("Python executable with Ultralytics, PyTorch and OpenCV"), QLineEdit::Normal,
            settings.value("python", fallback).toString(), &ok).trimmed();
        if (!ok || interpreter.isEmpty())
            return false;
        checkpoint = chosen;
        python = interpreter;
        settings.setValue("checkpoint", checkpoint);
        settings.setValue("python", python);
        modelMapping.clear();
        mappingDigest.clear();
        updateModelIndicator();
        return true;
    }

    QString confidenceKey() const
    {
        return "modelConfidence/" + QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(checkpoint).canonicalFilePath()));
    }

    std::optional<double> chooseConfidence(const QString &title, const QString &scope)
    {
        const QFileInfo model(checkpoint);
        const auto key = confidenceKey();
        QInputDialog dialog(this);
        dialog.setWindowTitle(title);
        dialog.setLabelText(tx("Run %1 on %2.\n\nMinimum detection confidence (0–1)")
                                .arg(model.fileName(), scope));
        dialog.setInputMode(QInputDialog::DoubleInput);
        dialog.setDoubleDecimals(2);
        dialog.setDoubleRange(0.0, 1.0);
        dialog.setDoubleStep(0.05);
        dialog.setDoubleValue(settings.value(key, 0.25).toDouble());
        dialog.setOkButtonText(tx("Run"));
        if (dialog.exec() != QDialog::Accepted)
            return std::nullopt;
        const double confidence = dialog.doubleValue();
        settings.setValue(key, confidence);
        return confidence;
    }

    enum class Scope { Current, All, Queue, Resume, Map };

    void autolabel(Scope scope)
    {
        if (!dataset || (scope == Scope::Current && !current())
            || ((!QFileInfo(checkpoint).isFile() || python.isEmpty()) && !chooseModel()))
            return;
        BatchPrediction batch;
        batch.projectPath = projectPath;
        batch.resume = scope == Scope::Resume;
        if (scope == Scope::Current) {
            batch.snapshot.append(*current());
        } else if (scope == Scope::Queue) {
            for (int i = 0; i < queueModel.rowCount(); ++i) {
                const int source = queueModel.index(i).data(Qt::UserRole).toInt();
                if (source >= 0)
                    batch.snapshot.append(images[source]);
            }
        } else if (scope != Scope::Map) {
            std::copy_if(images.cbegin(), images.cend(), std::back_inserter(batch.snapshot),
                         [](const Image &image) { return !image.removed; });
        }
        if (batch.snapshot.isEmpty() && scope != Scope::Map)
            return;
        const QString title = scope == Scope::Resume ? tx("Resume autolabeling")
            : scope == Scope::Map                    ? tx("Edit class mapping")
                                                     : tx("Autolabel");
        const auto confidence = scope == Scope::Map
            ? std::optional<double>(0.25)
            : chooseConfidence(title,
                               scope == Scope::Resume ? tx("unfinished images with these settings")
                                                      : tx("%1 images").arg(batch.snapshot.size()));
        if (!confidence)
            return;
        QString failure;
        try {
            runWithProgress(title, [&](const Dataset::Progress &progress) {
                batch.run(python, checkpoint, *confidence, progress, [&](const QJsonArray &classes) {
                    return batchMapping(classes, batch.modelDigest, scope == Scope::Map, false);
                });
            });
        } catch (const std::exception &error) {
            failure = QString::fromUtf8(error.what());
        }
        if (scope == Scope::Map && failure.isEmpty())
            return;
        const auto &saved = batch.saved;
        for (const int id : batch.completed) {
            auto &image = images[sourceRowForId(id)];
            ++image.revision;
            image.runKey = batch.runKey;
            image.inferenceError = batch.errors.value(id);
            image.inference = batch.errors.contains(id) ? "error" : batch.noDetections.contains(id) ? "none" : "done";
            if (saved.contains(id))
                image.reviewed = false;
        }
        const int first
            = scope == Scope::Current && current() && saved.contains(current()->id) ? int(current()->boxes.size()) : -1;
        if (first >= 0) {
            undo.append({ *current(), location() });
            redo.clear();
        }
        for (auto entry = saved.cbegin(); entry != saved.cend(); ++entry)
            images[sourceRowForId(entry.key())].boxes += entry.value();
        for (auto *history : { &undo, &redo }) {
            if (scope == Scope::Current)
                break;
            for (auto &entry : *history) {
                auto *image = std::get_if<Image>(&entry.state);
                if (!image)
                    continue;
                const auto additions = saved.constFind(image->id);
                if (additions == saved.cend())
                    continue;
                for (const auto &box : additions.value()) {
                    auto &previous = image->boxes;
                    if (std::none_of(previous.cbegin(), previous.cend(),
                                     [&](const ::Box &item) { return item.suggestionKey == box.suggestionKey; }))
                        previous.append(box);
                }
            }
        }
        refreshQueue(row(), first >= 0 ? first : boxList.currentRow());
        const auto summary
            = tx("Processed %1 of %2 images. Saved %3 pending suggestions. Errors %4. Already complete %5.")
                  .arg(batch.processed)
                  .arg(batch.snapshot.size())
                  .arg(batch.added)
                  .arg(batch.skipped)
                  .arg(batch.reused);
        statusBar()->showMessage(summary);
        if (!failure.isEmpty())
            throw std::runtime_error((summary + "\n" + failure).toStdString());
    }

    void populateClasses(const QMap<int, QString> &names, const QMap<int, int> &merges = {})
    {
        classColors = dataset ? dataset->classColors() : QMap<int, QColor>();
        category.clear();
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            category.addItem(colorSwatch(classColors.value(it.key(), defaultClassColor(it.key()))), it.value(), it.key());
        quickClasses->reload(positionKey, merges);
        QSet<int> hidden;
        for (const int id : hiddenClasses)
            if (names.contains(merges.value(id, id)))
                hidden.insert(merges.value(id, id));
        hiddenClasses = hidden;
        const QSignalBlocker block(&labelList);
        labelList.clear();
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            auto *item = new QListWidgetItem(QIcon(colorSwatch(classColors.value(it.key()))), it.value(), &labelList);
            item->setData(Qt::UserRole, it.key());
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setCheckState(hiddenClasses.contains(it.key()) ? Qt::Unchecked : Qt::Checked);
        }
    }

    void setClassesVisible(const QSet<int> &hidden)
    {
        hiddenClasses = hidden;
        const QSignalBlocker block(&labelList);
        for (int i = 0; i < labelList.count(); ++i) {
            auto *item = labelList.item(i);
            item->setCheckState(hidden.contains(item->data(Qt::UserRole).toInt()) ? Qt::Unchecked : Qt::Checked);
        }
        refreshKeepingClass();
    }

    void editClasses(bool quickAdd)
    {
        if (!dataset)
            return;
        QMap<int, QString> original;
        for (int i = 0; i < category.count(); ++i)
            original.insert(category.itemData(i).toInt(), category.itemText(i));
        const int active = category.currentData().toInt();
        const auto edits
            = editProjectClasses(this, original, classColors, dataset->nextClassId(), images, active, quickAdd);
        if (!edits)
            return;
        dataset->updateClasses(original, edits->names, edits->merges);
        dataset->setClassColors(edits->colors);
        const bool removed = std::any_of(original.keyBegin(), original.keyEnd(),
                                         [&](int id) { return !edits->names.contains(id); });
        const int selected = boxList.currentRow();
        const int preferred = row();
        if (removed) {
            // A prior snapshot could otherwise restore a box with a deleted class.
            undo.clear();
            redo.clear();
            settings.beginGroup(positionKey + "/models");
            for (const auto &key : settings.childKeys()) {
                auto mapping = settings.value(key).toMap();
                for (auto it = mapping.begin(); it != mapping.end();) {
                    const int id = it.value().toInt();
                    if (edits->merges.contains(id))
                        it.value() = edits->merges.value(id);
                    else if (original.contains(id) && !edits->names.contains(id)) {
                        it = mapping.erase(it);
                        continue;
                    }
                    ++it;
                }
                settings.setValue(key, mapping);
            }
            settings.endGroup();
            modelMapping.clear();
            mappingDigest.clear();
            images = dataset->images(true, true);
        }
        populateClasses(edits->names, edits->merges);
        if (removed)
            refreshQueue(preferred, -1, true);
        else
            refresh(selected);
        if (edits->draw >= 0) {
            // A new class is for the next drawing. Never relabel the selected box implicitly.
            boxList.setCurrentRow(-1);
            category.setCurrentIndex(category.findData(edits->draw));
            setTool(drawTool);
            canvas.setFocus();
            statusBar()->showMessage(tx("Draw with %1 · Press B to return to selection").arg(category.currentText()));
        } else {
            if (canvas.drawing || boxList.currentRow() < 0)
                category.setCurrentIndex(qMax(0, category.findData(edits->merges.value(active, active))));
            statusBar()->showMessage(tx("Project classes updated."));
        }
    }

    QMap<int, int> batchMapping(const QJsonArray &classes, const QString &digest, bool edit, bool existingOnly)
    {
        QMap<int, int> mapping;
        std::exception_ptr failure;
        QMetaObject::invokeMethod(
            this,
            [&] {
                try {
                    if (mapClasses(classes, digest, edit, existingOnly) && !edit)
                        mapping = modelMapping;
                } catch (...) {
                    failure = std::current_exception();
                }
            },
            Qt::BlockingQueuedConnection);
        if (failure)
            std::rethrow_exception(failure);
        return mapping;
    }

    bool mapClasses(const QJsonArray &detections, const QString &digest, bool edit, bool existingOnly)
    {
        const auto key = positionKey + "/models/" + digest;
        if (digest != mappingDigest) {
            mappingDigest = digest;
            modelMapping.clear();
            const auto stored = settings.value(key).toMap();
            for (auto it = stored.cbegin(); it != stored.cend(); ++it)
                if (it.value().toInt() < 0 || category.findData(it.value()) >= 0)
                    modelMapping.insert(it.key().toInt(), it.value().toInt());
        }
        QMap<int, QString> unmapped;
        for (const auto &value : detections) {
            const auto detection = value.toObject();
            const int id = detection.value("id").toInt();
            if (edit || !modelMapping.contains(id))
                unmapped.insert(id, detection.value("name").toString());
        }
        if (existingOnly) {
            // A user may have renamed or merged project classes since the first video.
            // Match unique names or explicit user mappings, never numeric positions.
            QMap<int, int> matched;
            for (auto it = unmapped.cbegin(); it != unmapped.cend(); ++it) {
                int target = -1;
                for (int i = 0; i < category.count(); ++i) {
                    if (category.itemText(i).compare(it.value(), Qt::CaseInsensitive) != 0)
                        continue;
                    if (target >= 0) {
                        target = -1;
                        break;
                    }
                    target = category.itemData(i).toInt();
                }
                if (target >= 0)
                    matched.insert(it.key(), target);
            }
            if (matched.size() == unmapped.size()) {
                for (auto it = matched.cbegin(); it != matched.cend(); ++it)
                    modelMapping.insert(it.key(), it.value());
                return true;
            }
        }
        if (unmapped.isEmpty())
            return true;
        auto *parent = QApplication::activeModalWidget();
        QDialog dialog(parent ? parent : this);
        dialog.setWindowTitle(tx("Map model classes to dataset classes"));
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
            nameEdit->setPlaceholderText(tx("New class name"));
            nameEdit->hide();
            pick->addItem(tx("Skip this class"), -1);
            for (int index = 0; index < category.count(); ++index) {
                const auto name = category.itemText(index);
                pick->addItem(category.itemIcon(index), name, category.itemData(index));
                if (name.compare(entry.value(), Qt::CaseInsensitive) == 0)
                    pick->setCurrentIndex(pick->count() - 1);
            }
            if (modelMapping.contains(entry.key()))
                pick->setCurrentIndex(pick->findData(modelMapping.value(entry.key())));
            if (!existingOnly) {
                if (!entry.value().trimmed().isEmpty())
                    pick->addItem(tx("Copy model class: %1").arg(entry.value()), copyClass);
                pick->addItem(tx("Create new class…"), createClass);
            }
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
                    QMessageBox::information(&dialog, tx("New class name"), tx("Enter a name for the new class."));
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
            for (int index = 0; index < classIds.size(); ++index)
                selectedMapping.insert(modelIds[index], classIds[index]);
            const int active = category.currentData().toInt();
            populateClasses(dataset->classes());
            category.setCurrentIndex(qMax(0, category.findData(active)));
        }
        for (auto entry = selectedMapping.cbegin(); entry != selectedMapping.cend(); ++entry)
            modelMapping.insert(entry.key(), entry.value());
        QVariantMap stored;
        for (auto it=modelMapping.cbegin(); it!=modelMapping.cend(); ++it)
            stored.insert(QString::number(it.key()), it.value());
        settings.setValue(key, stored);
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
        QMessageBox confirm(QMessageBox::Question, tx("Reject pending labels"),
                            tx("Reject all pending labels in this project?"), QMessageBox::Cancel, this);
        confirm.setInformativeText(tx("Pending labels: %L1\nAffected images: %L2").arg(labelCount).arg(batch.size()));
        auto *rejectButton = confirm.addButton(tx("Reject all"), QMessageBox::DestructiveRole);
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
        statusBar()->showMessage(tx("Rejected %L1 pending labels across %L2 images.").arg(labelCount).arg(batch.size()));
    }

    bool applyBulkReview(const Dataset::ReviewBatch &batch, bool rejected)
    {
        bool committed = false;
        runWithProgress(rejected ? tx("Reject pending labels") : tx("Restore pending labels"),
                        [&](const Dataset::Progress &progress) {
            committed = Dataset(projectPath).setSuggestionsRejected(batch, rejected, progress);
        });
        if (committed) {
            for (auto entry = batch.cbegin(); entry != batch.cend(); ++entry) {
                auto &image = images[sourceRowForId(entry.key())];
                ++image.revision;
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
        if (allPending
            && std::any_of(current()->boxes.cbegin(), current()->boxes.cend(), [this](const ::Box &box) {
                   return box.origin == "pending" && isHidden(box);
               })) {
            // As with marking an image reviewed, do not discard suggestions the reviewer cannot see.
            QMessageBox confirm(QMessageBox::Question, tx("Hidden boxes"),
                                tx("Some pending suggestions on this image are hidden. Reject them as well?"),
                                QMessageBox::Cancel, this);
            auto *rejectButton = confirm.addButton(tx("Reject all"), QMessageBox::DestructiveRole);
            confirm.setDefaultButton(QMessageBox::Cancel);
            confirm.setEscapeButton(QMessageBox::Cancel);
            confirm.exec();
            if (confirm.clickedButton() != rejectButton)
                return;
        }
        const auto zoom = canvas.manualZoom();
        change(
            [&](Image &image) {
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
            },
            true);
        if (!current())
            return;
        for (int index = 0; index < current()->boxes.size(); ++index) {
            const auto &box = current()->boxes[index];
            if (box.origin == "pending"
                && (filter() != ImageQueueModel::LowConfidence
                    || (box.confidence >= 0 && box.confidence < queueModel.confidenceLimit))) {
                boxList.setCurrentRow(index);
                if (zoom)
                    canvas.centerReviewBox(current()->boxes[index].rect, *zoom);
                break;
            }
        }
    }

    void scanDuplicates()
    {
        if (!dataset)
            return;
        DuplicateReport result;
        runWithProgress(tx("Find duplicate images"),
                        [&](const Dataset::Progress &progress) { result = findDuplicates(images, progress); });
        queueModel.duplicateIds = result.ids;
        if (!result.ids.isEmpty())
            queueFilter.setCurrentIndex(ImageQueueModel::Duplicates);
        refreshQueue(row());
        QMessageBox::information(
            this, tx("Duplicate review"),
            tx("%1 exact copies · %2 possible near duplicates\nReview the matching images before excluding any.\n\n%3")
                .arg(result.exact)
                .arg(result.similar)
                .arg(result.examples.join('\n')));
    }

    void relink()
    {
        if (!dataset)
            return;
        const auto folder
            = QFileDialog::getExistingDirectory(this, tx("New root containing the images folder"), dataset->root());
        if (folder.isEmpty())
            return;
        const bool legacy
            = std::any_of(images.cbegin(), images.cend(), [](const Image &image) { return image.digest.isEmpty(); });
        if (legacy
            && QMessageBox::question(
                   this, tx("Legacy project"),
                   tx("Some source files were missing during upgrade. Their original contents cannot be verified. "
                      "Use the selected files as the baseline for those images?"),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                != QMessageBox::Yes)
            return;
        bool linked = false;
        runWithProgress(tx("Relink images"), [&](const Dataset::Progress &progress) {
            linked = Dataset(projectPath).relocate(folder, progress, legacy);
        });
        if (linked)
            openProject(projectPath);
    }

    void restoreRemoved()
    {
        if (!dataset)
            return;
        QStringList names;
        QVector<int> rows;
        for (int i = 0; i < images.size(); ++i)
            if (images[i].removed) {
                rows.append(i);
                names.append(images[i].relative);
            }
        if (names.isEmpty()) {
            QMessageBox::information(this, tx("Removed images"), tx("No images have been removed."));
            return;
        }
        const auto name = QInputDialog::getItem(this, tx("Restore removed image"), tx("Image"), names, 0, false);
        if (name.isEmpty())
            return;
        const int index = rows.at(names.indexOf(name));
        auto &image = images[index];
        const auto previous = location();
        auto restored = image;
        restored.removed = false;
        saveChange(image, restored);
        undo.append({ image, previous });
        redo.clear();
        image = restored;
        queueFilter.setCurrentIndex(ImageQueueModel::All);
        refreshQueue(index);
    }

    void resolveIssues()
    {
        if (!current() || current()->issues.isEmpty()) {
            QMessageBox::information(this, tx("Label issues"), tx("No unresolved label issues on this image."));
            return;
        }
        const auto issue
            = QInputDialog::getItem(this, tx("Label issues"), tx("Select an invalid row"), current()->issues, 0, false);
        if (issue.isEmpty())
            return;
        QMessageBox box(QMessageBox::Question, tx("Resolve invalid row"), issue, QMessageBox::Cancel, this);
        auto *draw = box.addButton(tx("Replace by drawing"), QMessageBox::AcceptRole);
        auto *discard = box.addButton(tx("Discard row"), QMessageBox::DestructiveRole);
        box.exec();
        if (box.clickedButton() == discard)
            change([&](Image &image) { image.issues.removeOne(issue); });
        else if (box.clickedButton() == draw) {
            replacement = issue;
            setTool(drawTool);
            statusBar()->showMessage(tx("Draw the replacement box. Changing images cancels the replacement."));
        }
    }

    void nearbyFrames()
    {
        if (!current() || current()->frame < 0 || !current()->videoId) {
            QMessageBox::information(this, tx("Nearby frames"), tx("Select a frame in a video project with a linked source."));
            return;
        }
        const int videoId = current()->videoId;
        QString source = dataset->videoSource(videoId);
        if (!QFileInfo(source).isFile()) {
            source = QFileDialog::getOpenFileName(this, tx("Locate original video"), lastVideoFolder());
            if (!source.isEmpty())
                rememberVideoFolder(source);
        }
        if (source.isEmpty() || (python.isEmpty() && !chooseModel()))
            return;
        QTemporaryDir job;
        if (!job.isValid())
            throw std::runtime_error(job.errorString().toStdString());
        const auto digest = dataset->videoHash(videoId);
        const int center = current()->frame;
        QJsonObject result;
        runWithProgress(tx("Read neighboring frames"), [&](const Dataset::Progress &progress) {
            result = runFrameTool(python, job.path(), source,
                                  { "--frame", QString::number(center), "--digest", digest }, progress);
        });
        if (result.isEmpty())
            return;
        QSet<int> existing;
        for (const auto &image : images)
            if (image.videoId == videoId && !image.removed)
                existing.insert(image.frame);
        const int frame = showFrameGrid(this, job.path(), result, existing);
        if (frame < 0)
            return;
        int scene = 1, nearest = -1;
        for (const auto &image : images)
            if (image.videoId == videoId && image.frame <= frame && image.frame > nearest) {
                nearest = image.frame;
                scene = image.scene;
            }
        const auto path = job.filePath(QString("images/train/f%1.jpg").arg(frame, 10, 10, QChar('0')));
        const int id = dataset->addFrame(path, scene, frame, videoId);
        auto loaded = dataset->images(true, true, videoId);
        const auto added
            = std::find_if(loaded.cbegin(), loaded.cend(), [&](const Image &image) { return image.id == id; });
        if (added == loaded.cend())
            throw std::runtime_error(tx("Cannot load added frame. Reopen this project.").toStdString());
        images.append(*added);
        queueFilter.setCurrentIndex(ImageQueueModel::All);
        refreshQueue(images.size() - 1);
        statusBar()->showMessage(tx("Frame added for manual review or autolabeling."));
    }

    QString lastVideoFolder() const
    {
        // Climb to the nearest folder that still exists, e.g. after a USB drive or share is renamed.
        QString folder = settings.value("video/lastFolder").toString();
        while (!folder.isEmpty() && !QFileInfo(folder).isDir()) {
            const auto parent = QFileInfo(folder).absolutePath();
            if (parent == folder)
                return {};
            folder = parent;
        }
        return folder;
    }

    void rememberVideoFolder(const QString &file)
    {
        settings.setValue("video/lastFolder", QFileInfo(file).absolutePath());
    }

    void importVideo(bool append = false)
    {
        if (append && !dataset)
            return;
        const auto source = QFileDialog::getOpenFileName(
            this, tx("Open video"), lastVideoFolder(),
            tx("Videos (*.mp4 *.mkv *.avi *.mov *.webm *.m4v *.mts *.ts);;All files (*)"));
        if (source.isEmpty())
            return;
        rememberVideoFolder(source);
        if (!append && (!QFileInfo(checkpoint).isFile() || python.isEmpty()) && !chooseModel())
            return;
        if (python.isEmpty()) {
            bool ok = false;
            const auto interpreter
                = QInputDialog::getText(this, tx("Video environment"), tx("Python executable with OpenCV and NumPy"),
                                        QLineEdit::Normal, QStandardPaths::findExecutable("python"), &ok)
                      .trimmed();
            if (!ok || interpreter.isEmpty())
                return;
            python = interpreter;
            settings.setValue("python", python);
        }

        const QString operation = append ? tx("Add video to project") : tx("Import video and autolabel");
        QDialog dialog(this);
        dialog.setWindowTitle(operation);
        auto *form = new QFormLayout(&dialog);
        const QFileInfo file(source);
        form->addRow(tx("Video"), new QLabel(file.fileName()));
        QLineEdit *destination = nullptr;
        QCheckBox *annotate = nullptr;
        if (append) {
            auto *target = new QLabel(QDir::toNativeSeparators(projectPath));
            target->setWordWrap(true);
            form->addRow(tx("Open project"), target);
            annotate = new QCheckBox(tx("Autolabel only the new frames"));
            annotate->setObjectName("autolabelNewFrames");
            annotate->setChecked(QFileInfo(checkpoint).isFile());
            form->addRow(annotate);
        } else {
            destination = new QLineEdit(file.dir().filePath(file.completeBaseName() + "-frames"));
            auto *browse = new QPushButton(tx("Browse…"));
            auto *path = new QHBoxLayout;
            path->addWidget(destination);
            path->addWidget(browse);
            form->addRow(tx("New project folder"), path);
            connect(browse, &QPushButton::clicked, &dialog, [&] {
                const auto directory = QFileDialog::getExistingDirectory(&dialog, tx("Choose parent folder"),
                                                                         QFileInfo(destination->text()).absolutePath());
                if (!directory.isEmpty())
                    destination->setText(QDir(directory).filePath(QFileInfo(destination->text()).fileName()));
            });
        }
        auto *model
            = new QLabel(QFileInfo(checkpoint).isFile() ? QFileInfo(checkpoint).fileName() : tx("Select on import"));
        model->setToolTip(checkpoint);
        form->addRow(tx("Model"), model);
        const int step = settings.value("video/step", 30).toInt();
        auto *sampling = new QComboBox;
        sampling->addItem(tx("Scene and local changes + regular samples"), -1);
        sampling->addItem(tx("Scene and local changes only"), 0);
        sampling->addItem(tx("Every frame"), 1);
        sampling->setCurrentIndex(sampling->findData(step > 1 ? -1 : step));
        form->addRow(tx("Keep"), sampling);
        auto *interval = new QSpinBox;
        interval->setRange(2, 100000);
        interval->setSuffix(tx(" frames"));
        interval->setValue(step > 1 ? step : 30);
        form->addRow(tx("Sample interval"), interval);
        auto *threshold = new QSpinBox;
        threshold->setRange(1, 100);
        threshold->setSuffix("%");
        threshold->setValue(settings.value("video/threshold", 20).toInt());
        form->addRow(tx("Scene change threshold"), threshold);
        auto *confidence = new QDoubleSpinBox;
        confidence->setRange(0, 1);
        confidence->setSingleStep(0.05);
        confidence->setValue(settings.value(confidenceKey(), 0.25).toDouble());
        form->addRow(tx("Minimum confidence"), confidence);
        auto *help = new QLabel;
        help->setWordWrap(true);
        form->addRow(help);
        const auto explain = [=] {
            const bool all = sampling->currentData().toInt() == 1;
            const bool autoLabel = !annotate || annotate->isChecked();
            model->setEnabled(autoLabel);
            confidence->setEnabled(autoLabel);
            interval->setEnabled(sampling->currentData().toInt() == -1);
            help->setText(
                (all ? tx("Save every decoded frame. This can take a lot of disk space. "
                          "The threshold only affects scene numbering.")
                     : tx("Save each detected scene’s endpoints and local changes between samples. "
                          "Lower the threshold for smaller changes. Brief events can still be missed. "
                          "Choose Every frame for full coverage."))
                + "\n\n"
                + (append ? tx("This adds a separate video group. Existing annotations and classes are preserved.")
                          : tx("The project uses all model classes. Frames without detections stay available for "
                               "manual labeling.")));
        };
        if (annotate)
            connect(annotate, &QCheckBox::toggled, &dialog, explain);
        connect(sampling, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, explain);
        explain();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(append ? tx("Add video") : tx("Import and autolabel"));
        auto *preview = buttons->addButton(tx("Preview…"), QDialogButtonBox::ActionRole);
        connect(preview, &QPushButton::clicked, &dialog, [&] {
            guarded([&] {
                QTemporaryDir job;
                if (!job.isValid())
                    throw std::runtime_error(job.errorString().toStdString());
                const int mode = sampling->currentData().toInt();
                const QStringList args { "--step", QString::number(mode < 0 ? interval->value() : mode), "--threshold",
                                         QString::number(threshold->value()) };
                QJsonObject result;
                runWithProgress(tx("Preview video"), [&](const Dataset::Progress &progress) {
                    result = runFrameTool(python, job.path(), source, args, progress);
                });
                if (!result.isEmpty())
                    showFrameGrid(&dialog, job.path(), result);
            });
        });
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            if (append) {
                dialog.accept();
                return;
            }
            const QFileInfo target(destination->text().trimmed());
            if (target.fileName().isEmpty() || target.exists() || target.isSymLink() || !target.dir().exists()) {
                QMessageBox::information(&dialog, tx("New project folder"),
                                         tx("Enter a new folder name inside an existing directory."));
                destination->setFocus();
                return;
            }
            dialog.accept();
        });
        dialog.setMinimumWidth(530);
        if (dialog.exec() != QDialog::Accepted)
            return;
        const int mode = sampling->currentData().toInt();
        const bool autolabelNew = !annotate || annotate->isChecked();
        if (autolabelNew && !QFileInfo(checkpoint).isFile() && !chooseModel())
            return;
        const VideoImport video { source,
                                  append ? QString() : QFileInfo(destination->text().trimmed()).absoluteFilePath(),
                                  mode == -1 ? interval->value() : mode,
                                  threshold->value(),
                                  append ? projectPath : QString(),
                                  autolabelNew };
        const double minimum = confidence->value();
        settings.setValue("video/step", video.step);
        settings.setValue("video/threshold", video.threshold);
        if (autolabelNew)
            settings.setValue(confidenceKey(), minimum);
        BatchPrediction batch;
        std::exception_ptr failure;
        try {
            runWithProgress(operation, [&](const Dataset::Progress &progress) {
                batch.run(
                    python, checkpoint, minimum, progress,
                    [&](const QJsonArray &classes) { return batchMapping(classes, batch.modelDigest, false, true); },
                    &video);
            });
        } catch (...) {
            failure = std::current_exception();
        }
        int count = 0, manual = 0;
        if (!batch.projectPath.isEmpty()) {
            if (append) {
                // IDs of the new frames follow all existing rows. Keep the current undo history.
                auto added = dataset->images(true, true, batch.videoId);
                const int first = images.size();
                count = added.size();
                manual = std::count_if(added.cbegin(), added.cend(), ImageQueueModel::isUnlabeled);
                images += added;
                queueModel.collapsed.remove(batch.videoId);
                updateVideoFilter(-1);
                const QSignalBlocker block(&queueFilter);
                queueFilter.setCurrentIndex(ImageQueueModel::All);
                confidenceLimit.hide();
                refreshQueue(first, -1, true);
                queue.scrollTo(queue.currentIndex(), QAbstractItemView::PositionAtCenter);
            } else {
                openProject(batch.projectPath);
                count = images.size();
                manual = std::count_if(images.cbegin(), images.cend(), ImageQueueModel::isUnlabeled);
            }
        }
        if (failure)
            std::rethrow_exception(failure);
        if (!count)
            return;
        const auto title = autolabelNew && batch.processed != count ? tx("Autolabeling stopped")
            : append                                                ? tx("Video added")
                                                                    : tx("Video project");
        auto summary = tx("Saved %1 of %2 decoded frames from %3 detected scenes.").append('\n')
                           .arg(count)
                           .arg(batch.decoded)
                           .arg(batch.scenes);
        if (autolabelNew)
            summary += tx("Analyzed %1 frames. Skipped %2. Saved %3 pending suggestions.").append('\n')
                           .arg(batch.processed - batch.skipped)
                           .arg(batch.skipped)
                           .arg(batch.added);
        summary += tx("Use the Unlabeled filter to review %1 frames without boxes.").append("\n\n%2")
                       .arg(manual)
                       .arg(batch.projectPath);
        if (batch.reported > batch.decoded)
            QMessageBox::warning(this, title,
                                 tx("The video reports %1 frames. Decoding may have "
                                    "stopped early. Check the last saved frame.").append("\n\n")
                                         .arg(batch.reported)
                                     + summary);
        else
            QMessageBox::information(this, title, summary);
    }

    void importDataset(const QString &yaml, const QString &path)
    {
        const QStringList conventions { tx("As displayed by the training loader (apply EXIF)"),
                                        tx("Stored pixels (legacy BoundingFox coordinates)") };
        const auto choice = QInputDialog::getItem(this, tx("Image orientation"),
                                                  tx("For photos with EXIF rotation, which orientation do the labels use?"),
                                                  conventions, 0, false);
        if (choice.isEmpty())
            return;
        bool imported = false;
        runWithProgress(tx("Import dataset"), [&](const Dataset::Progress &progress) {
            imported = Dataset::create(path, yaml, progress, choice == conventions.first());
        });
        if (imported) {
            openProject(path);
            const auto notes = dataset->notices();
            if (!notes.isEmpty())
                QMessageBox::information(this, tx("Import notes"), tx("%1 notices. See Dataset overview for the full list.").append("\n\n%2")
                                         .arg(notes.size()).arg(notes.mid(0,5).join('\n')));
        }
    }

    void runWithProgress(const QString &title,
                         const std::function<void(const Dataset::Progress &)> &operation)
    {
        QProgressDialog dialog(tx("Preparing…"), tx("Cancel"), 0, 0, this);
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
                        const auto message = tx("%1… %2 images processed").arg(txDynamic(stage)).arg(count);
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
            QMessageBox::critical(this, "BoundingFox", QString::fromUtf8(error.what()));
        }
    }

    // Run a text setter now and again whenever the interface language changes.
    void translated(std::function<void()> apply)
    {
        apply();
        translators.push_back(std::move(apply));
    }

    template <typename Target> void tip(Target *target, const char *text)
    {
        translated([target, text] { target->setToolTip(tx(text)); });
    }

    template <typename Parent> QMenu *addMenu(Parent *parent, const char *title)
    {
        auto *created = parent->addMenu(QString());
        translated([created, title] { created->setTitle(tx(title)); });
        return created;
    }

    void retranslate()
    {
        for (const auto &apply : translators)
            apply();
        updateModelIndicator();
        projectName->setPath(dataset ? projectPath : QString(), tx("No project open"));
        if (dataset) {
            const QSignalBlocker block(&videoFilter);
            updateVideoFilter(queueModel.selectedVideo);
        }
        queue.viewport()->update();
        refreshKeepingClass();
    }

    void applyTheme(const QString &choice, bool repaint = true)
    {
        // Applying a theme can itself report a color scheme change.
        if (applyingTheme)
            return;
        applyingTheme = true;
        Theme::apply(choice);
        // Style the workbench and status bar only. A sheet on the window itself would also apply to
        // every dialog and slow down large ones such as Manage Classes.
        const auto sheet = Theme::workbenchStyleSheet();
        centralWidget()->setStyleSheet(sheet);
        statusBar()->setStyleSheet(sheet);
        for (auto *option : themeActions->actions())
            option->setChecked(option->data().toString() == Theme::preference());
        applyingTheme = false;
        if (!repaint)
            return;
        queue.viewport()->update();
        refreshKeepingClass();
    }

    void buildViewMenu(QMenu *view)
    {
        auto *theme = addMenu(view, "Theme");
        themeActions = new QActionGroup(this);
        using Choice = std::pair<const char *, const char *>;
        for (const auto &[value, label] : std::array<Choice, 3> { { { "system", TX_NOOP("System") }, { "light", TX_NOOP("Light") }, { "dark", TX_NOOP("Dark") } } }) {
            auto *option = theme->addAction(QString());
            const char *text = label;
            translated([option, text] { option->setText(tx(text)); });
            option->setCheckable(true);
            option->setData(QString(value));
            themeActions->addAction(option);
            connect(option, &QAction::triggered, this, [this, option] { applyTheme(option->data().toString()); });
        }
        auto *language = addMenu(view, "Language");
        auto *languages = new QActionGroup(this);
        for (const auto &[value, label] : std::array<Choice, 3> { { { "system", "" }, { "en", "English" }, { "uk", "Українська" } } }) {
            auto *option = language->addAction(QString::fromUtf8(label));
            if (!*label)
                translated([option] { option->setText(tx("System")); });
            option->setCheckable(true);
            option->setChecked(Language::preference() == value);
            option->setData(QString(value));
            languages->addAction(option);
            connect(option, &QAction::triggered, this, [option] { Language::apply(option->data().toString()); });
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
            if (Theme::preference() == "system")
                applyTheme("system");
        });
#endif
    }

    void updateHiddenIndicator()
    {
        hiddenIndicator->setVisible(!hiddenClasses.isEmpty());
        hiddenIndicator->setText(tx("Hidden classes: %1 · Show all").arg(hiddenClasses.size()));
    }

    void updateLabelCounts()
    {
        updateHiddenIndicator();
        QMap<int, int> counts;
        if (current())
            for (const auto &box : current()->boxes)
                if (box.origin != "rejected")
                    ++counts[box.category];
        const QSignalBlocker block(&labelList);
        for (int i = 0; i < labelList.count(); ++i) {
            auto *item = labelList.item(i);
            const int id = item->data(Qt::UserRole).toInt();
            const auto name = category.itemText(category.findData(id));
            item->setText(counts.value(id) ? QString("%1  (%2)").arg(name).arg(counts.value(id)) : name);
            item->setToolTip(tx("ID %1 · %2 boxes on this image. Clear the check box to hide them.")
                                 .arg(id)
                                 .arg(counts.value(id)));
        }
    }

    QAction *action(QMenu *group, const char *label, const QKeySequence &key, std::function<void()> callback)
    {
        auto *item = group->addAction(QString());
        translated([item, label] { item->setText(tx(label)); });
        addAction(item);
        item->setShortcut(key);
        connect(item, &QAction::triggered, this, [this, callback] { if (!busy) guarded(callback); });
        return item;
    }

    ImageQueueModel::Filter filter() const
    {
        return static_cast<ImageQueueModel::Filter>(queueFilter.currentIndex());
    }

    int row() const
    {
        const auto index = queue.currentIndex();
        return index.isValid() ? index.data(Qt::UserRole).toInt() : -1;
    }

    void stepImage(int delta)
    {
        int nextRow = queue.currentIndex().row() + delta;
        while (nextRow >= 0 && nextRow < queueModel.rowCount()
               && queueModel.index(nextRow).data(ImageQueueModel::HeaderVideo).isValid())
            nextRow += delta;
        const auto next = queueModel.index(nextRow);
        if (next.isValid())
            queue.setCurrentIndex(next);
        else if (filter() == ImageQueueModel::Unlabeled && current() && !ImageQueueModel::isUnlabeled(*current()))
            refreshQueue(row());
    }

    void showQueueImage(int selected = -1)
    {
        replacement.clear();
        const auto *image = current();
        QString error;
        try {
            canvas.showImage(image);
        } catch (const std::exception &failure) {
            error = QString::fromUtf8(failure.what());
        }
        refresh(selected);
        if (!error.isEmpty())
            statusBar()->showMessage(error);
    }

    void refreshQueue(int preferred, int selected = -1, bool forceLoad = false, int changed = -1)
    {
        const int previous = row();
        const QSignalBlocker block(queue.selectionModel());
        if (changed < 0)
            queueModel.rebuild(filter());
        else
            queueModel.updateImage(changed, changed == previous && changed == preferred);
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
        undoAction->setEnabled(!undo.isEmpty());
        redoAction->setEnabled(!redo.isEmpty());
        addClassAction->setEnabled(dataset != nullptr);
        manageClassesAction->setEnabled(dataset != nullptr);
        customizeClassesAction->setEnabled(dataset != nullptr);
        addVideoAction->setEnabled(dataset != nullptr);
        removeImage->setEnabled(current() != nullptr);
        reviewed->setEnabled(current() != nullptr);
        reviewed->setChecked(current() && current()->reviewed);
        markEmpty->setEnabled(current() && ImageQueueModel::isUnlabeled(*current()));
        rejectProject->setEnabled(!queueModel.pendingImageRows().isEmpty());
        const auto count = queueModel.visibleImages();
        const QLocale locale;
        queueCount->setText(filter() != ImageQueueModel::All || count != queueModel.totalImages()
            ? QString("%1 / %2").arg(locale.toString(count), locale.toString(queueModel.totalImages()))
            : locale.toString(count));
        queue.viewport()->update();
        if (!current()) {
            boxList.setCards(-1, {});
            imageTitle->setText(!dataset ? tx("Open a project or import a dataset")
                : !queueModel.totalImages() ? tx("No images in this dataset")
                : filter() == ImageQueueModel::Duplicates ? tx("Use Project → Find duplicate images") : tx("No matching images"));
            imageTitle->setToolTip({});
            pendingLabel->clear();
            updateLabelCounts();
            rejectAll->setEnabled(false);
            statusBar()->clearMessage();
            updateSelection(-1);
            return;
        }
        imageTitle->setText(current()->videoId ? queueModel.groupNames.value(current()->videoId)
                                    + "  /  " + tx("Frame %1 · Scene %2").arg(current()->frame).arg(current()->scene)
                                               : QFileInfo(current()->source).fileName());
        imageTitle->setToolTip(current()->relative);
        int pending = 0;
        // Rejected boxes keep a hidden card: canvas selection and Undo use box indices throughout the session.
        QVector<BoxCard> cards;
        cards.reserve(current()->boxes.size());
        for (const auto &box : current()->boxes) {
            pending += box.origin == "pending";
            cards.append(cardOf(box));
        }
        boxList.setCards(current()->id, cards);
        rejectAll->setEnabled(pending > 0);
        pendingLabel->setText(tx("%1 pending in image").arg(pending));
        updateLabelCounts();
        if (selected >= boxList.count() || (selected >= 0 && boxList.item(selected)->isHidden()))
            selected = -1;
        if (selected < 0
            && (filter() == ImageQueueModel::Pending || filter() == ImageQueueModel::LowConfidence
                || filter() == ImageQueueModel::EmptyConflict)) {
            const auto &boxes = current()->boxes;
            const auto first = std::find_if(boxes.cbegin(), boxes.cend(), [this](const ::Box &box) {
                return box.origin == "pending"
                    && (filter() != ImageQueueModel::LowConfidence
                        || (box.confidence >= 0 && box.confidence < queueModel.confidenceLimit));
            });
            if (first != boxes.cend())
                selected = int(first - boxes.cbegin());
        }
        boxList.setCurrentRow(selected);
        if (selected >= 0)
            category.setCurrentIndex(category.findData(current()->boxes[selected].category));
        updateSelection(selected);
        statusBar()->showMessage(tx("%1 × %2 · %3 · %4 label issues%5%6%7")
            .arg(current()->size.width()).arg(current()->size.height()).arg(labelStateText(current()->labelState))
            .arg(current()->issues.size()).arg(current()->empty ? " · " + tx("marked empty") : QString())
            .arg(" · " + (current()->reviewed ? tx("reviewed") : tx("unreviewed")))
            .arg(current()->inferenceError.isEmpty() ? QString() : " · " + current()->inferenceError));
    }

    // Redraw after a change of visibility, theme or language. refresh() shows the class of the selected
    // box, which in drawing mode would silently replace the class chosen for the next box.
    void refreshKeepingClass()
    {
        const auto chosen = category.currentData();
        refresh(boxList.currentRow());
        if (canvas.drawing && chosen.isValid())
            category.setCurrentIndex(category.findData(chosen));
    }

    static QString labelStateText(const QString &state)
    {
        // The state of the source label file, as recorded on import.
        return state == "missing"   ? tx("missing")
            : state == "empty"     ? tx("empty")
            : state == "populated" ? tx("populated")
            : state == "invalid"   ? tx("invalid")
                                   : state;
    }

    void applyClass()
    {
        if (!canvas.drawing && category.currentIndex() >= 0)
            setSelectedClass(category.currentData().toInt());
    }

    void setSelectedClass(int id)
    {
        const int selected = boxList.currentRow();
        if (!current() || selected < 0 || current()->boxes[selected].origin == "rejected"
            || current()->boxes[selected].category == id)
            return;
        if (current()->boxes[selected].isLocked()) {
            category.setCurrentIndex(category.findData(current()->boxes[selected].category));
            statusBar()->showMessage(tx("This box is locked. Unlock it on its card to edit it."));
            return;
        }
        change([&](Image &image) { image.boxes[selected].category = id; });
    }

    void deleteSelectedBox()
    {
        const int row = boxList.currentRow();
        if (!current() || row < 0 || current()->boxes[row].origin == "rejected" || current()->boxes[row].isLocked())
            return;
        const bool modelBox = !current()->boxes[row].suggestionKey.isEmpty();
        change([&](Image &image) {
            if (modelBox)
                image.boxes[row].origin = "rejected";
            else
                image.boxes.removeAt(row);
        });
        statusBar()->showMessage(modelBox ? tx("Rejected model box. Undo restores it.")
                                          : tx("Deleted box. Undo restores it."));
    }

    void duplicateSelectedBox()
    {
        const int row = boxList.currentRow();
        if (!current() || row < 0)
            return;
        const int id = current()->boxes[row].category;
        auto rect = current()->boxes[row].rect;
        // Offset the copy to make it visible, towards the side of the image that has room.
        const auto shift = [](double start, double length, double limit) {
            const double step = qMin(10.0, length / 2);
            return start + length + step <= limit ? step : -qMin(step, start);
        };
        rect.translate(shift(rect.x(), rect.width(), current()->size.width()),
                       shift(rect.y(), rect.height(), current()->size.height()));
        change([&](Image &image) {
            image.boxes.append({ id, rect, "manual" });
            image.empty = false;
        }, false, int(current()->boxes.size()));
        statusBar()->showMessage(tx("Duplicated box. Drag the copy into place."));
    }

    bool isHidden(const ::Box &box) const { return box.hidden || hiddenClasses.contains(box.category); }

    BoxCard cardOf(const ::Box &box) const
    {
        BoxCard card;
        card.category = box.category;
        card.name = category.itemText(category.findData(box.category));
        card.origin = box.origin == "pending" ? tx("pending")
            : box.origin == "approved"        ? tx("approved")
            : box.origin == "manual"          ? tx("manual")
            : box.origin == "imported"        ? tx("imported")
                                              : box.origin;
        if (box.confidence >= 0)
            card.score = QString("%1%").arg(box.confidence * 100, 0, 'f', 1);
        card.color = classColors.value(box.category, defaultClassColor(box.category));
        card.rejected = box.origin == "rejected";
        card.pending = box.origin == "pending";
        card.hidden = box.hidden;
        card.classHidden = hiddenClasses.contains(box.category);
        card.locked = box.isLocked();
        return card;
    }

    // Run an edit on the box of a card. Selecting the box shows its class in the class selector, which
    // in drawing mode would silently replace the class chosen for the next box.
    void editFromCard(int index, const std::function<void()> &edit)
    {
        if (busy || !current() || index < 0 || index >= current()->boxes.size())
            return;
        const auto chosen = category.currentData();
        guarded([&] {
            boxList.setCurrentRow(index);
            edit();
        });
        if (canvas.drawing && chosen.isValid())
            category.setCurrentIndex(category.findData(chosen));
    }

    void cardAction(int index, BoxCards::Action action)
    {
        using Action = BoxCards::Action;
        if (busy || !current() || index < 0 || index >= current()->boxes.size())
            return;
        auto &box = current()->boxes[index];
        switch (action) {
        case Action::Hide:
            box.hidden = !box.hidden;
            boxList.setCard(index, cardOf(box));
            // The selected box is always drawn, so hiding it also clears the selection.
            if (box.hidden && boxList.currentRow() == index)
                boxList.setCurrentRow(-1);
            updateSelection(boxList.currentRow());
            break;
        case Action::Lock:
            box.locked = !box.locked;
            boxList.setCard(index, cardOf(box));
            updateSelection(boxList.currentRow());
            break;
        case Action::Approve:
            editFromCard(index, [this] { review(ReviewAction::Approve); });
            break;
        case Action::Reject:
            editFromCard(index, [this] { review(ReviewAction::Reject); });
            break;
        case Action::Delete:
            editFromCard(index, [this] { deleteSelectedBox(); });
            break;
        case Action::Duplicate:
            editFromCard(index, [this] { duplicateSelectedBox(); });
            break;
        case Action::Zoom:
            editFromCard(index, [this, index] { canvas.zoomToBox(current()->boxes[index].rect); });
            break;
        default:
            break;
        }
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

    void saveChange(const Image &before, Image &after)
    {
        after.revision = before.revision;
        if (before.removed != after.removed) {
            dataset->setImageRemoved(after.id, after.removed, before.revision);
            ++after.revision;
        } else {
            dataset->save(after);
        }
    }

    void change(const std::function<void(Image &)> &edit, bool focusReviewBox = false,
                std::optional<int> selectedAfter = {})
    {
        const auto previous = location(focusReviewBox);
        auto updated = *current();
        edit(updated);
        if (updated.removed == current()->removed && updated.reviewed == current()->reviewed && !updated.empty)
            updated.reviewed = false;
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
        auto entry = from.last();
        const auto previous = location();
        int changedRow = -1;
        if (auto *prior = std::get_if<Image>(&entry.state)) {
            const int imageRow = sourceRowForId(prior->id);
            auto &image = images[imageRow];
            prior->inference = image.inference;
            prior->inferenceError = image.inferenceError;
            prior->runKey = image.runKey;
            // Hiding and locking are not edits, so Undo leaves them as they are.
            if (prior->boxes.size() == image.boxes.size()) {
                for (int i = 0; i < image.boxes.size(); ++i) {
                    prior->boxes[i].hidden = image.boxes[i].hidden;
                    prior->boxes[i].locked = image.boxes[i].locked;
                }
            }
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
    bool applyingTheme = false;
    std::vector<std::function<void()>> translators;
    QActionGroup *themeActions = nullptr;
    QMap<int, QColor> classColors;
    QSet<int> hiddenClasses;
    QListWidget labelList;
    QToolButton *hiddenIndicator = nullptr;
    QSettings settings;
    QTimer saveTimer;
    QString positionKey;
    std::optional<QVariantMap> scrollToRestore;
    QString projectPath;
    QString checkpoint;
    QString python;
    QMap<int, int> modelMapping;
    QString mappingDigest;
    std::unique_ptr<Dataset> dataset;
    QVector<Image> images;
    History undo;
    History redo;
    ImageQueueModel queueModel{images};
    QListView queue;
    QComboBox videoFilter;
    QComboBox queueFilter;
    QDoubleSpinBox confidenceLimit;
    QString replacement;
    Canvas canvas;
    QComboBox category;
    BoxCards boxList { category };
    QuickClasses *quickClasses;
    QMenuBar *menu;
    QLabel *queueCount;
    QLabel *imageTitle;
    PathLabel *projectName;
    QLabel *pendingLabel;
    QAction *approve;
    QAction *reject;
    QAction *rejectAll;
    QAction *rejectProject;
    QAction *removeImage;
    QAction *markEmpty;
    QAction *reviewed;
    QAction *deleteBox;
    QAction *chooseModelAction;
    QAction *addVideoAction;
    QAction *addClassAction;
    QAction *manageClassesAction;
    QAction *customizeClassesAction;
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
    auto *brand = new QLabel("BoundingFox");
    brand->setObjectName("brand");
    top->addWidget(brand);
    top->addSpacing(8);
    auto *workbenchLabel = new QLabel;
    translated([workbenchLabel] { workbenchLabel->setText(tx("Workbench")); });
    top->addWidget(workbenchLabel);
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
    auto heading = [this](const char *text) {
        auto *label = new QLabel;
        label->setObjectName("sectionTitle");
        translated([label, text] { label->setText(tx(text)); });
        return label;
    };
    auto toolButton = [this](QAction *action, const char *text) {
        auto *button = new QToolButton;
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setFocusPolicy(Qt::NoFocus);
        translated([action, button, text] {
            action->setIconText(tx(text));
            button->setText(tx(text));
        });
        return button;
    };
    auto *library = new QWidget;
    auto *left = new QVBoxLayout(library);
    left->setContentsMargins(9, 13, 9, 8);
    auto *queueHeader = new QHBoxLayout;
    queueHeader->addWidget(heading("IMAGE QUEUE"));
    queueHeader->addStretch();
    queueCount = new QLabel;
    translated([this] {
        queueCount->setAccessibleName(tx("Visible image count"));
        queueCount->setToolTip(tx("Images shown in the queue. When filtered, the second number is the project total."));
    });
    queueHeader->addWidget(queueCount);
    left->addLayout(queueHeader);
    videoFilter.setObjectName("videoFilter");
    translated([this] {
        videoFilter.setAccessibleName(tx("Source video"));
        videoFilter.setToolTip(tx("Choose one recording or show all groups. Click a group name to collapse or expand it."));
    });
    videoFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    videoFilter.setMinimumContentsLength(12);
    videoFilter.hide();
    left->addWidget(&videoFilter);
    static constexpr const char *filters[] = {
        TX_NOOP("All images"),      TX_NOOP("Pending only"),     TX_NOOP("Unlabeled"),
        TX_NOOP("Low confidence"),  TX_NOOP("Unreviewed"),       TX_NOOP("Empty with detections"),
        TX_NOOP("Label issues"),    TX_NOOP("Not processed"),    TX_NOOP("Inference errors"),
        TX_NOOP("No matching detections"), TX_NOOP("One per scene"), TX_NOOP("Duplicate candidates")
    };
    for (int i = 0; i < int(std::size(filters)); ++i)
        queueFilter.addItem(QString());
    translated([this] {
        for (int i = 0; i < int(std::size(filters)); ++i)
            queueFilter.setItemText(i, tx(filters[i]));
        queueFilter.setAccessibleName(tx("Image filter"));
        queueFilter.setToolTip(tx("Unlabeled shows images with no annotations or pending suggestions, unless marked empty."));
        confidenceLimit.setPrefix(tx("Below "));
    });
    left->addWidget(&queueFilter);
    confidenceLimit.setRange(0,1);
    confidenceLimit.setSingleStep(0.05);
    confidenceLimit.setValue(0.5);
    confidenceLimit.hide();
    left->addWidget(&confidenceLimit);
    queue.setModel(&queueModel);
    queue.viewport()->installEventFilter(this);
    queue.setItemDelegate(new QueueDelegate(queue, images));
    queue.setUniformItemSizes(true);
    queue.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    queue.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    queue.setMouseTracking(true);
    queue.setObjectName("imageQueue");
    left->addWidget(&queue, 1);
    auto *rejectProjectButton = toolButton(rejectProject, "Reject all pending in project…");
    rejectProjectButton->setObjectName("rejectProjectPending");
    rejectProjectButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    left->addWidget(rejectProjectButton);
    auto *removeButton = toolButton(removeImage, "Remove image from dataset");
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
    hiddenIndicator = new QToolButton;
    hiddenIndicator->setObjectName("hiddenClasses");
    hiddenIndicator->setToolButtonStyle(Qt::ToolButtonTextOnly);
    hiddenIndicator->setFocusPolicy(Qt::NoFocus);
    hiddenIndicator->hide();
    tip(hiddenIndicator, "Show all hidden classes");
    connect(hiddenIndicator, &QToolButton::clicked, this, [this] { setClassesVisible({}); });
    info->addWidget(hiddenIndicator);
    auto *fit = new QPushButton;
    translated([fit] { fit->setText(tx("Fit")); });
    connect(fit, &QPushButton::clicked, this, [this] { canvas.fit(); });
    info->addWidget(fit);
    center->addLayout(info);
    tip(&canvas, "Drag a box to move it or a corner to resize. Middle-drag to pan. Double-click to fit the image.");
    center->addWidget(&canvas, 1);
    auto *tools = new QHBoxLayout;
    tools->setContentsMargins(9, 7, 9, 7);
    tools->setSpacing(4);
    tools->addWidget(toolButton(selectTool, "Select"));
    tools->addWidget(toolButton(drawTool, "Draw"));
    tools->addWidget(toolButton(panTool, "Pan"));
    tools->addStretch();
    center->addLayout(tools);
    auto *legend = new QLabel;
    translated([legend] {
        legend->setText(QString("┄ %1      ━ %2      %3")
                            .arg(tx("Pending"), tx("Annotation"), tx("Box color = class color")));
    });
    legend->setTextFormat(Qt::PlainText);
    legend->setContentsMargins(13, 1, 8, 8);
    center->addWidget(legend);
    split->addWidget(stage);

    auto *panel = new QWidget;
    panel->setObjectName("inspector");
    auto *right = new QVBoxLayout(panel);
    right->setContentsMargins(13, 13, 13, 13);
    right->setSpacing(6);
    // Rows of one group sit close together. A line with wider gaps separates the groups.
    auto separateGroup = [right] {
        auto *line = new QWidget;
        line->setObjectName("groupSeparator");
        line->setAttribute(Qt::WA_StyledBackground);
        line->setFixedHeight(1);
        right->addSpacing(6);
        right->addWidget(line);
        right->addSpacing(6);
    };
    right->addWidget(heading("INSPECTOR"));
    // Objects and labels side by side, as in the CVAT sidebar.
    auto *tabs = new QTabWidget;
    tabs->setObjectName("inspectorTabs");
    tabs->setDocumentMode(true);
    boxList.setObjectName("boxList");
    tabs->addTab(&boxList, QString());
    auto *labelsPage = new QWidget;
    auto *labelsLayout = new QVBoxLayout(labelsPage);
    labelsLayout->setContentsMargins(0, 4, 0, 0);
    labelsLayout->setSpacing(2);
    labelList.setObjectName("classVisibility");
    labelList.setItemDelegate(new VisibilityDelegate(&labelList));
    labelsLayout->addWidget(&labelList, 1);
    auto *labelButtons = new QHBoxLayout;
    auto *showAll = new QToolButton;
    showAll->setObjectName("labelsShowAll");
    auto *hideAll = new QToolButton;
    hideAll->setObjectName("labelsHideAll");
    labelButtons->addWidget(showAll);
    labelButtons->addWidget(hideAll);
    labelButtons->addStretch();
    labelsLayout->addLayout(labelButtons);
    tabs->addTab(labelsPage, QString());
    translated([tabs, showAll, hideAll] {
        tabs->setTabText(0, tx("Objects"));
        tabs->setTabText(1, tx("Labels"));
        tabs->setTabToolTip(1, tx("Show or hide boxes of each class on the image"));
        showAll->setText(tx("Show all"));
        hideAll->setText(tx("Hide all"));
    });
    connect(showAll, &QToolButton::clicked, this, [this] { setClassesVisible({}); });
    connect(hideAll, &QToolButton::clicked, this, [this] {
        QSet<int> all;
        for (int i = 0; i < labelList.count(); ++i)
            all.insert(labelList.item(i)->data(Qt::UserRole).toInt());
        setClassesVisible(all);
    });
    connect(&labelList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        auto hidden = hiddenClasses;
        const int id = item->data(Qt::UserRole).toInt();
        if (item->checkState() == Qt::Checked)
            hidden.remove(id);
        else
            hidden.insert(id);
        setClassesVisible(hidden);
    });
    right->addWidget(tabs, 1);
    separateGroup();
    auto *classLabel = new QLabel;
    translated([classLabel] { classLabel->setText(tx("Selected class")); });
    classLabel->setBuddy(&category);
    right->addWidget(classLabel);
    category.setObjectName("selectedClass");
    category.setMinimumContentsLength(9);
    category.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    tip(&category, "Change the selected box class, or choose the class for a new box.");
    auto *classRow = new QHBoxLayout;
    classRow->setSpacing(6);
    classRow->addWidget(&category, 1);
    auto *addClass = toolButton(addClassAction, "+");
    addClass->setObjectName("addClass");
    translated([addClass] { addClass->setAccessibleName(tx("Add class")); });
    addClass->setMinimumWidth(32);
    classRow->addWidget(addClass);
    right->addLayout(classRow);
    quickClasses = new QuickClasses(category, settings, customizeClassesAction, [this](int id) {
        if (!dataset || busy)
            return;
        const int index = category.findData(id);
        if (index >= 0) {
            category.setCurrentIndex(index);
            guarded([this] { applyClass(); });
        }
    });
    right->addWidget(quickClasses);
    separateGroup(); // Decisions about the selected box
    auto *decisions = new QHBoxLayout;
    auto *approveButton = toolButton(approve, "Approve  Y");
    approveButton->setObjectName("approve");
    auto *rejectButton = toolButton(reject, "Reject  N");
    rejectButton->setObjectName("reject");
    for (auto *button : { approveButton, rejectButton }) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        decisions->addWidget(button);
    }
    right->addLayout(decisions);
    separateGroup(); // Status of the whole image
    auto *reviewTools = new QHBoxLayout;
    reviewTools->addWidget(toolButton(markEmpty, "Empty  E"));
    reviewTools->addWidget(toolButton(reviewed, "Reviewed  R"));
    right->addLayout(reviewTools);
    auto *rejectAllButton = toolButton(rejectAll, "Reject pending on this image");
    rejectAllButton->setObjectName("rejectAllPending");
    rejectAllButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    right->addWidget(rejectAllButton);
    separateGroup(); // Editing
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
    projectName = new PathLabel;
    projectName->setPath({}, tx("No project open"));
    pendingLabel = new QLabel;
    statusBar()->addPermanentWidget(projectName);
    statusBar()->addPermanentWidget(pendingLabel);
    applyTheme(Theme::preference(), false);
}

std::unique_ptr<QMainWindow> createEditor(const QString &path)
{
    auto window = std::make_unique<Window>();
    if (!path.isEmpty())
        window->openProject(path);
    return window;
}
