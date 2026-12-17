#pragma once

#include "dataset.h"
#include <optional>

class QWidget;

struct ClassEdits {
    QMap<int, QString> names;
    QMap<int, int> merges;
    QMap<int, QColor> colors;
    int draw = -1;
};

std::optional<ClassEdits> editProjectClasses(QWidget *parent, const QMap<int, QString> &original,
                                             const QMap<int, QColor> &colors, qint64 next,
                                             const QVector<Image> &images, int active, bool quickAdd);
