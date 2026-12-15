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
    explicit ThumbnailJob(std::function<void()> decode) : decode(std::move(decode)) {}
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
        return {};
    const int sourceRow = visible[index.row()];
    if (role == Qt::UserRole)
        return sourceRow;
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole)
        return images[sourceRow].relative;
    return {};
}

void ImageQueueModel::rebuild(bool pendingOnly)
{
    beginResetModel();
    filtered = pendingOnly;
    visible.clear();
    pendingRows.clear();
    visible.reserve(images.size());
    total = 0;
    for (int i = 0; i < images.size(); ++i) {
        if (images[i].removed)
            continue;
        ++total;
        const bool pending = hasPending(images[i]);
        if (pending)
            pendingRows.insert(i);
        if (!filtered || pending)
            visible.append(i);
    }
    endResetModel();
}

void ImageQueueModel::updateImage(int imageRow)
{
    const auto it = std::lower_bound(visible.cbegin(), visible.cend(), imageRow);
    const int position = int(it - visible.cbegin());
    const bool present = it != visible.cend() && *it == imageRow;
    const bool pending = !images[imageRow].removed && hasPending(images[imageRow]);
    if (pending)
        pendingRows.insert(imageRow);
    else
        pendingRows.remove(imageRow);
    const bool needed = !images[imageRow].removed && (!filtered || pending);
    if (present && needed) {
        emit dataChanged(index(position), index(position));
    } else if (present) {
        beginRemoveRows({}, position, position);
        visible.removeAt(position);
        endRemoveRows();
    } else if (needed) {
        beginInsertRows({}, position, position);
        visible.insert(position, imageRow);
        endInsertRows();
    }
}

QModelIndex ImageQueueModel::nearest(int imageRow) const
{
    const auto it = std::lower_bound(visible.cbegin(), visible.cend(), imageRow);
    return index(it == visible.cend() ? visible.size() - 1 : int(it - visible.cbegin()));
}

QueueDelegate::QueueDelegate(QListView &view, const QVector<Image> &images)
    : QStyledItemDelegate(&view), view(view), images(images)
{
    workers.setMaxThreadCount(2);
}

QueueDelegate::~QueueDelegate()
{
    workers.waitForDone();
}

QSize QueueDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const
{
    return {100, qMax(53, 2 * option.fontMetrics.height() + 12)};
}

void QueueDelegate::requestThumbnail(const QString &path) const
{
    if (loading.size() >= 2 || loading.contains(path))
        return;
    loading.insert(path);
    workers.start(new ThumbnailJob([this, path] {
        QImageReader reader(path);
        reader.setAutoTransform(false);
        const auto size = reader.size();
        if (size.isValid())
            reader.setScaledSize(size.scaled(96, 72, Qt::KeepAspectRatio));
        const auto image = reader.read().scaled(96, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(const_cast<QueueDelegate *>(this), [this, path, image] {
            thumbnails.insert(path, new QPixmap(QPixmap::fromImage(image)));
            loading.remove(path);
            view.viewport()->update();
        }, Qt::QueuedConnection);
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
    if (const auto *pixmap = thumbnails.object(image.source)) {
        if (!pixmap->isNull()) {
            const QSize size = pixmap->size().scaled(tile.size(), Qt::KeepAspectRatio);
            QRect target(QPoint(), size);
            target.moveCenter(tile.center());
            p->drawPixmap(target, *pixmap, pixmap->rect());
        }
    } else {
        requestThumbnail(image.source);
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
    p->drawText(QRect(left, title.bottom(), width, title.height()), Qt::AlignVCenter | Qt::AlignLeft,
                QString::number(pending) + " pending");
    p->restore();
}
