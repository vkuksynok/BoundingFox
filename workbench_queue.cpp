#include "workbench_queue.h"

#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QRunnable>
#include <algorithm>
#include <functional>

namespace {
class ThumbnailJob final : public QRunnable {
public:
    explicit ThumbnailJob(std::function<void()> decode)
        : decode(std::move(decode))
    {
    }
    void run() override { decode(); }

private:
    std::function<void()> decode;
};
}

namespace {
bool hasPending(const Image &image)
{
    return std::any_of(image.boxes.cbegin(), image.boxes.cend(),
                       [](const Box &box) { return box.origin == "pending"; });
}
}

int ImageQueueModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : visible.size();
}

QVariant ImageQueueModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= visible.size())
        return { };
    const int sourceRow = visible[index.row()];
    if (role == Qt::UserRole)
        return sourceRow;
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole)
        return images[sourceRow].relative;
    return { };
}

bool ImageQueueModel::isUnlabeled(const Image &image)
{
    return !image.removed && !image.empty && std::all_of(image.boxes.cbegin(), image.boxes.cend(), [](const Box &box) {
        return box.origin == "rejected";
    });
}

bool ImageQueueModel::matches(int imageRow) const
{
    const auto &image = images[imageRow];
    if (image.removed)
        return false;
    switch (filter) {
    case All:
        return true;
    case Pending:
        return pendingRows.contains(imageRow);
    case Unlabeled:
        return isUnlabeled(image);
    case LowConfidence:
        return std::any_of(image.boxes.cbegin(), image.boxes.cend(), [&](const Box &box) {
            return box.origin == "pending" && box.confidence >= 0 && box.confidence < confidenceLimit;
        });
    case Unreviewed:
        return !image.reviewed;
    case EmptyConflict:
        return image.empty && pendingRows.contains(imageRow);
    case Issues:
        return !image.issues.isEmpty();
    case NotRun:
        return image.inference.isEmpty();
    case Failed:
        return image.inference == "error";
    case NoDetections:
        return image.inference == "none";
    case Scenes:
        return representatives.contains(imageRow);
    case Duplicates:
        return duplicateIds.contains(image.id);
    }
    return false;
}

bool ImageQueueModel::precedes(int left, int right) const
{
    if (right < 0 || right >= images.size())
        return left < right;
    if (images[left].frame != images[right].frame)
        return images[left].frame < images[right].frame;
    return left < right;
}

void ImageQueueModel::rebuild(Filter selected)
{
    beginResetModel();
    filter = selected;
    visible.clear();
    representatives.clear();
    QSet<int> scenes;
    pendingRows.clear();
    visible.reserve(images.size());
    total = 0;
    for (int i = 0; i < images.size(); ++i) {
        if (images[i].removed)
            continue;
        ++total;
        const auto scene = images[i].scene;
        if (filter == Scenes && scene > 0 && !scenes.contains(scene)) {
            scenes.insert(scene);
            representatives.insert(i);
        }
        const bool pending = hasPending(images[i]);
        if (pending)
            pendingRows.insert(i);
        if (matches(i))
            visible.append(i);
    }
    if (!images.isEmpty() && images.first().frame >= 0)
        std::sort(visible.begin(), visible.end(), [this](int a, int b) { return precedes(a, b); });
    endResetModel();
}

void ImageQueueModel::updateImage(int imageRow, bool keepEditing)
{
    const auto it
        = std::lower_bound(visible.cbegin(), visible.cend(), imageRow, [this](int a, int b) { return precedes(a, b); });
    const int position = int(it - visible.cbegin());
    const bool present = it != visible.cend() && *it == imageRow;
    const bool pending = !images[imageRow].removed && hasPending(images[imageRow]);
    if (pending)
        pendingRows.insert(imageRow);
    else
        pendingRows.remove(imageRow);
    // Let the reviewer draw more than one box before leaving an unlabeled frame.
    const bool editing = keepEditing && filter == Unlabeled && present && !images[imageRow].empty
        && !images[imageRow].removed && !pending;
    const bool needed = editing || matches(imageRow);
    if (present && needed) {
        emit dataChanged(index(position), index(position));
    } else if (present) {
        beginRemoveRows({ }, position, position);
        visible.removeAt(position);
        endRemoveRows();
    } else if (needed) {
        beginInsertRows({ }, position, position);
        visible.insert(position, imageRow);
        endInsertRows();
    }
}

QModelIndex ImageQueueModel::nearest(int imageRow) const
{
    const auto it
        = std::lower_bound(visible.cbegin(), visible.cend(), imageRow, [this](int a, int b) { return precedes(a, b); });
    return index(it == visible.cend() ? visible.size() - 1 : int(it - visible.cbegin()));
}

QueueDelegate::QueueDelegate(QListView &view, const QVector<Image> &images)
    : QStyledItemDelegate(&view)
    , view(view)
    , images(images)
{
    workers.setMaxThreadCount(2);
}

QueueDelegate::~QueueDelegate()
{
    workers.waitForDone();
}

QSize QueueDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const
{
    return { 100, qMax(53, 2 * option.fontMetrics.height() + 12) };
}

void QueueDelegate::requestThumbnail(const QString &path, const QString &key, bool upright) const
{
    if (loading.size() >= 2 || loading.contains(key))
        return;
    loading.insert(key);
    workers.start(new ThumbnailJob([this, path, key, upright] {
        QImageReader reader(path);
        reader.setAutoTransform(upright);
        const auto size = reader.size();
        if (size.isValid())
            reader.setScaledSize(size.scaled(96, 72, Qt::KeepAspectRatio));
        const auto image = reader.read().scaled(96, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(
            const_cast<QueueDelegate *>(this),
            [this, key, image] {
                thumbnails.insert(key, new QPixmap(QPixmap::fromImage(image)));
                loading.remove(key);
                view.viewport()->update();
            },
            Qt::QueuedConnection);
    }));
}

void QueueDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (!index.isValid())
        return;
    const auto &image = images[index.data(Qt::UserRole).toInt()];
    const auto r = option.rect.adjusted(2, 1, -2, -1);
    p->save();
    p->setClipRect(r);
    const bool selected = option.state & QStyle::State_Selected;
    if (selected || (option.state & QStyle::State_MouseOver)) {
        p->setPen(Qt::NoPen);
        p->setBrush(selected ? QColor("#e1eedc") : QColor("#edf1eb"));
        p->drawRoundedRect(r, 5, 5);
    }
    const QRect tile(r.left() + 6, r.center().y() - 17, 46, 34);
    p->fillRect(tile, QColor("#344139"));
    const auto key = image.source + (image.upright ? "/upright" : "/raw") + QString::fromLatin1(image.digest);
    if (const auto *pixmap = thumbnails.object(key)) {
        if (!pixmap->isNull()) {
            const QSize size = pixmap->size().scaled(tile.size(), Qt::KeepAspectRatio);
            QRect target(QPoint(), size);
            target.moveCenter(tile.center());
            p->drawPixmap(target, *pixmap, pixmap->rect());
        }
    } else {
        requestThumbnail(image.source, key, image.upright);
    }
    const int left = tile.right() + 9;
    const int width = qMax(0, r.right() - left - 5);
    p->setPen(QColor("#1d2921"));
    const QRect title(left, r.top() + 2, width, r.height() / 2);
    p->drawText(title, Qt::AlignLeft | Qt::AlignVCenter,
                option.fontMetrics.elidedText(QFileInfo(image.relative).fileName(), Qt::ElideMiddle, width));
    const auto pending = std::count_if(image.boxes.cbegin(), image.boxes.cend(),
                                       [](const Box &box) { return box.origin == "pending"; });
    p->setPen(QColor("#536359"));
    const auto status = image.inference == "error" ? QString("Inference error")
        : !image.issues.isEmpty()                  ? QString("Label issues")
        : image.empty && pending                   ? QString("Empty · check")
        : pending                                  ? QString::number(pending) + " pending"
        : image.reviewed                           ? "Reviewed"
        : image.empty                              ? "Marked empty"
        : ImageQueueModel::isUnlabeled(image)      ? "Unlabeled"
                                                   : "Labeled";
    p->drawText(QRect(left, title.bottom(), width, title.height()), Qt::AlignVCenter | Qt::AlignLeft, status);
    p->restore();
}
