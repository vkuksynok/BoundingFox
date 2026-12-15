#pragma once

#include "dataset.h"
#include <QCache>
#include <QAbstractListModel>
#include <QListView>
#include <QSet>
#include <QStyledItemDelegate>
#include <QThreadPool>

class ImageQueueModel final : public QAbstractListModel {
public:
    explicit ImageQueueModel(const QVector<Image> &images) : images(images) {}
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    void rebuild(bool pendingOnly);
    void updateImage(int imageRow);
    QModelIndex nearest(int imageRow) const;
    int totalImages() const { return total; }
    const QSet<int> &pendingImageRows() const { return pendingRows; }
private:
    const QVector<Image> &images;
    QVector<int> visible;
    QSet<int> pendingRows;
    bool filtered = false;
    int total = 0;
};

// Decode only visible thumbnails. The project can contain tens of thousands of images.
class QueueDelegate final : public QStyledItemDelegate {
public:
    QueueDelegate(QListView &view, const QVector<Image> &images);
    ~QueueDelegate() override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override;

private:
    void requestThumbnail(const QString &path) const;
    QListView &view;
    const QVector<Image> &images;
    mutable QCache<QString, QPixmap> thumbnails{128};
    mutable QSet<QString> loading;
    mutable QThreadPool workers;
};
