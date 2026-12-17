#include "workbench_queue.h"
#include "i18n.h"
#include "theme.h"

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
    if (sourceRow < 0) {
        const int video = -1 - sourceRow;
        if (role == HeaderVideo)
            return video;
        if (role == GroupExpanded)
            return !collapsed.contains(video);
        if (role == GroupCount)
            return tx("%1 / %2 images").arg(groupCounts.value(video)).arg(groupTotals.value(video));
        if (role == Qt::DisplayRole || role == Qt::ToolTipRole)
            return groupNames.value(video);
        return role == Qt::UserRole ? QVariant(-1) : QVariant();
    }
    if (role == Qt::UserRole)
        return sourceRow;
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole)
        return images[sourceRow].relative;
    return { };
}

Qt::ItemFlags ImageQueueModel::flags(const QModelIndex &index) const
{
    if (!index.isValid() || index.row() >= visible.size() || visible[index.row()] < 0)
        return Qt::NoItemFlags;
    return QAbstractListModel::flags(index);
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
    if (image.removed || (selectedVideo >= 0 && image.videoId != selectedVideo))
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
    const int leftVideo = left < 0 ? -1 - left : images[left].videoId;
    const int rightVideo = right < 0 ? -1 - right : images[right].videoId;
    if (leftVideo != rightVideo)
        return leftVideo < rightVideo;
    if (left < 0 || right < 0)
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
    groupCounts.clear();
    groupTotals.clear();
    headerCount = 0;
    representatives.clear();
    QSet<QPair<int, int>> scenes;
    pendingRows.clear();
    visible.reserve(images.size());
    total = 0;
    for (int i = 0; i < images.size(); ++i) {
        if (images[i].removed)
            continue;
        ++total;
        const int video = images[i].videoId;
        ++groupTotals[video];
        const auto scene = images[i].sceneKey();
        if (filter == Scenes && images[i].scene > 0 && !scenes.contains(scene)) {
            scenes.insert(scene);
            representatives.insert(i);
        }
        const bool pending = hasPending(images[i]);
        if (pending)
            pendingRows.insert(i);
        if (matches(i)) {
            ++groupCounts[video];
            if (!grouped() || !collapsed.contains(video))
                visible.append(i);
        }
    }
    if (grouped()) {
        for (auto it = groupTotals.cbegin(); it != groupTotals.cend(); ++it) {
            visible.append(-1 - it.key());
            ++headerCount;
        }
    }
    if (grouped() || !groupNames.isEmpty() || (!images.isEmpty() && images.first().frame >= 0))
        std::sort(visible.begin(), visible.end(), [this](int a, int b) { return precedes(a, b); });
    endResetModel();
}

void ImageQueueModel::updateImage(int imageRow, bool keepEditing)
{
    const int video = images[imageRow].videoId;
    if (grouped() && collapsed.contains(video)) {
        rebuild(filter);
        return;
    }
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
        --groupCounts[video];
        endRemoveRows();
    } else if (needed) {
        beginInsertRows({ }, position, position);
        visible.insert(position, imageRow);
        ++groupCounts[video];
        endInsertRows();
    }
    if (grouped() && present != needed) {
        const int header = visible.indexOf(-1 - video);
        if (header >= 0)
            emit dataChanged(index(header), index(header));
    }
}

QModelIndex ImageQueueModel::nearest(int imageRow) const
{
    int pos = 0;
    if (imageRow >= images.size())
        pos = visible.size();
    else if (imageRow >= 0)
        pos = int(std::lower_bound(visible.cbegin(), visible.cend(), imageRow,
                                   [this](int a, int b) { return precedes(a, b); })
                  - visible.cbegin());
    while (pos < visible.size() && visible[pos] < 0)
        ++pos;
    if (pos == visible.size()) {
        --pos;
        while (pos >= 0 && visible[pos] < 0)
            --pos;
    }
    return index(pos);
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
    const auto r = option.rect.adjusted(2, 1, -2, -1);
    p->save();
    p->setClipRect(r);
    const auto &theme = Theme::colors();
    if (index.data(ImageQueueModel::HeaderVideo).isValid()) {
        p->setPen(Qt::NoPen);
        p->setBrush(theme.queueHeader);
        p->drawRoundedRect(r, 5, 5);
        p->setBrush(theme.queueHeaderText);
        p->save();
        p->translate(r.left() + 13, r.center().y());
        p->setRenderHint(QPainter::Antialiasing);
        if (index.data(ImageQueueModel::GroupExpanded).toBool())
            p->rotate(90);
        const QPointF arrow[] = { { -3, -5 }, { 3, 0 }, { -3, 5 } };
        p->drawPolygon(arrow, 3);
        p->restore();
        p->setPen(theme.queueHeaderText);
        const QRect title(r.left() + 24, r.top() + 2, qMax(0, r.width() - 29), r.height() / 2);
        auto font = option.font;
        font.setBold(true);
        p->setFont(font);
        p->drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                    QFontMetrics(font).elidedText(index.data().toString(), Qt::ElideMiddle, title.width()));
        p->setFont(option.font);
        p->drawText(title.translated(0, title.height() - 2), Qt::AlignVCenter | Qt::AlignLeft,
                    index.data(ImageQueueModel::GroupCount).toString());
        p->restore();
        return;
    }
    const auto &image = images[index.data(Qt::UserRole).toInt()];
    const bool selected = option.state & QStyle::State_Selected;
    if (selected || (option.state & QStyle::State_MouseOver)) {
        p->setPen(Qt::NoPen);
        p->setBrush(selected ? theme.soft : theme.queueHover);
        p->drawRoundedRect(r, 5, 5);
    }
    const QRect tile(r.left() + 6, r.center().y() - 17, 46, 34);
    p->fillRect(tile, theme.queueTile);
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
    p->setPen(theme.text);
    const QRect title(left, r.top() + 2, width, r.height() / 2);
    const auto name = image.videoId ? tx("Frame %1 · Scene %2").arg(image.frame).arg(image.scene)
                                    : QFileInfo(image.relative).fileName();
    p->drawText(title, Qt::AlignLeft | Qt::AlignVCenter, option.fontMetrics.elidedText(name, Qt::ElideMiddle, width));
    const auto pending = std::count_if(image.boxes.cbegin(), image.boxes.cend(),
                                       [](const Box &box) { return box.origin == "pending"; });
    p->setPen(theme.muted);
    const auto status = image.inference == "error" ? tx("Inference error")
        : !image.issues.isEmpty()                  ? tx("Label issues")
        : image.empty && pending                   ? tx("Empty · check")
        : pending                                  ? tx("%1 pending").arg(pending)
        : image.reviewed                           ? tx("Reviewed")
        : image.empty                              ? tx("Marked empty")
        : ImageQueueModel::isUnlabeled(image)      ? tx("Unlabeled")
                                                   : tx("Labeled");
    p->drawText(QRect(left, title.bottom(), width, title.height()), Qt::AlignVCenter | Qt::AlignLeft, status);
    p->restore();
}
