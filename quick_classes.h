#pragma once

#include <QMap>
#include <QVector>
#include <QWidget>
#include <functional>

class QComboBox;
class QEvent;
class QGridLayout;
class QLabel;
class QSettings;
class QToolButton;

class QuickClasses final : public QWidget {
public:
    QuickClasses(QComboBox &classes, QSettings &settings, QAction *customize, const std::function<void(int)> &select);
    void reload(const QString &projectKey, const QMap<int, int> &merges = { });
    void configure();

protected:
    void changeEvent(QEvent *event) override;

private:
    void retranslate();
    QLabel *title;
    QToolButton *edit;
    QAction *customize;
    static constexpr int limit = 4;
    QComboBox &classes;
    QSettings &settings;
    QString key;
    QVector<int> ids;
    QGridLayout *grid;
    QVector<QToolButton *> buttons;
    void save();
    void updateButtons();
    void updateSelection();
};
