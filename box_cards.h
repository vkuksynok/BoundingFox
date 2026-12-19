#pragma once

#include <QColor>
#include <QListWidget>
#include <QPersistentModelIndex>
#include <QVector>
#include <functional>

class QComboBox;

struct BoxCard {
    int category = -1;
    QString name;
    QString origin;
    QString score;
    QColor color;
    bool rejected = false; // Keeps its row so that rows match box indices, but is not shown.
    bool pending = false;
    bool hidden = false;
    bool classHidden = false;
    bool locked = false;
};

// Boxes of the current image as cards with their own controls, like the object list in CVAT.
// Cards are painted rather than built from widgets, so images with hundreds of boxes stay fast.
class BoxCards final : public QListWidget {
public:
    enum class Action { ChooseClass, Approve, Reject, Lock, Hide, Delete, Menu, Zoom, Duplicate };

    // The class selector on a card shares the items of `classes`.
    explicit BoxCards(QComboBox &classes);

    // Cards of the same image keep the scroll position.
    void setCards(int image, const QVector<BoxCard> &values);
    void setCard(int row, const BoxCard &value);
    const BoxCard &card(int row) const { return cards[row]; }
    // Area of a control in viewport coordinates. Empty if the card does not have it.
    QRect controlRect(int row, Action action) const;
    bool available(int row, Action action) const;

    std::function<void(int row, Action action)> act;
    std::function<void(int row, int category)> setClass;

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    class Delegate;
    struct Control {
        int row = -1;
        Action action = Action::Menu;
        bool operator==(const Control &other) const { return row == other.row && action == other.action; }
    };
    Control controlAt(const QPoint &point) const;
    static QString actionText(const BoxCard &card, Action action);
    void setHovered(const Control &control);
    void trigger(const Control &control);
    void chooseClass(int row);
    void showMenu(int row, const QPoint &position);
    void fillItem(int row);

    QComboBox &classes;
    QComboBox *picker;
    QPersistentModelIndex pickedRow;
    QVector<BoxCard> cards;
    int shownImage = -1;
    Control hovered;
    Control pressed;
};
