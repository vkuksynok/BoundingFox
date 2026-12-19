#include "box_cards.h"
#include "i18n.h"
#include "theme.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QToolTip>

namespace {
using Action = BoxCards::Action;

constexpr int iconSide = 22;
constexpr int strip = 6;

int titleHeight(const QFontMetrics &metrics) { return qMax(iconSide, metrics.height() + 2); }
int fieldHeight(const QFontMetrics &metrics) { return metrics.height() + 9; }
int cardHeight(const QFontMetrics &metrics) { return 4 + 4 + titleHeight(metrics) + 3 + fieldHeight(metrics) + 7; }

QRect cardFrame(const QRect &item) { return item.adjusted(0, 2, -1, -2); }

// Buttons in the upper right corner, from left to right.
QVector<Action> buttons(const BoxCard &card)
{
    if (card.pending)
        return { Action::Approve, Action::Reject, Action::Hide, Action::Menu };
    return { Action::Lock, Action::Hide, Action::Delete, Action::Menu };
}

QRect areaOf(const BoxCard &card, const QRect &item, const QFontMetrics &metrics, Action action)
{
    const QRect frame = cardFrame(item);
    if (action == Action::ChooseClass)
        return QRect(frame.left() + strip + 6, frame.top() + 4 + titleHeight(metrics) + 3,
                     frame.width() - strip - 12, fieldHeight(metrics));
    const auto shown = buttons(card);
    const int index = int(shown.indexOf(action));
    if (index < 0)
        return {};
    return QRect(frame.right() - 3 - (int(shown.size()) - index) * iconSide + 1,
                 frame.top() + 4 + (titleHeight(metrics) - iconSide) / 2, iconSide, iconSide);
}

QColor mix(const QColor &from, const QColor &to, double share)
{
    const auto blend = [share](int a, int b) { return int(a + (b - a) * share); };
    return QColor(blend(from.red(), to.red()), blend(from.green(), to.green()), blend(from.blue(), to.blue()));
}

// Icons are drawn on a 16 x 16 grid in the text color, so they follow the theme and the screen scale.
void drawIcon(QPainter &painter, const QRect &area, const BoxCard &card, Action action, const QColor &color)
{
    painter.save();
    painter.translate(QRectF(area).center() - QPointF(8, 8));
    painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    const auto line = [&](std::initializer_list<QPointF> points) {
        painter.drawPolyline(points.begin(), int(points.size()));
    };
    switch (action) {
    case Action::Approve:
        line({ { 3, 8.5 }, { 6.5, 12 }, { 13, 4.5 } });
        break;
    case Action::Reject:
        line({ { 4, 4 }, { 12, 12 } });
        line({ { 12, 4 }, { 4, 12 } });
        break;
    case Action::Lock: {
        // The shackle of an open lock ends above the body.
        QPainterPath shackle;
        shackle.moveTo(5, 7);
        shackle.lineTo(5, 5);
        shackle.arcTo(QRectF(5, 2, 6, 6), 180, -180);
        if (card.locked)
            shackle.lineTo(11, 7);
        painter.drawPath(shackle);
        if (card.locked)
            painter.setBrush(color);
        painter.drawRoundedRect(QRectF(3, 7.5, 10, 6.5), 1.5, 1.5);
        break;
    }
    case Action::Hide: {
        QPainterPath eye;
        eye.moveTo(1.5, 8);
        eye.quadTo(8, 0.5, 14.5, 8);
        eye.quadTo(8, 15.5, 1.5, 8);
        painter.drawPath(eye);
        painter.drawEllipse(QPointF(8, 8), 2, 2);
        if (card.hidden || card.classHidden)
            line({ { 3, 13.5 }, { 13, 2.5 } });
        break;
    }
    case Action::Delete:
        line({ { 2.5, 4 }, { 13.5, 4 } });
        line({ { 6, 4 }, { 6, 2 }, { 10, 2 }, { 10, 4 } });
        line({ { 4, 4 }, { 4.7, 14 }, { 11.3, 14 }, { 12, 4 } });
        line({ { 6.7, 7 }, { 6.7, 11 } });
        line({ { 9.3, 7 }, { 9.3, 11 } });
        break;
    case Action::Menu:
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        for (const double y : { 3.5, 8.0, 12.5 })
            painter.drawEllipse(QPointF(8, y), 1.4, 1.4);
        break;
    default:
        break;
    }
    painter.restore();
}

// Covers the class field of a card only while its popup is open.
class ClassPicker final : public QComboBox {
public:
    using QComboBox::QComboBox;
    void hidePopup() override
    {
        QComboBox::hidePopup();
        hide();
    }
};
}

class BoxCards::Delegate final : public QStyledItemDelegate {
public:
    explicit Delegate(BoxCards *list)
        : QStyledItemDelegate(list)
        , list(list)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return { 120, cardHeight(option.fontMetrics) };
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const int row = index.row();
        const auto &card = list->cards[row];
        const auto &theme = Theme::colors();
        const auto &metrics = option.fontMetrics;
        const bool current = index == list->currentIndex();
        const QRect frame = cardFrame(option.rect);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setFont(option.font);

        QPainterPath shape;
        shape.addRoundedRect(QRectF(frame).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        painter->fillPath(shape, mix(theme.panel, card.color, current ? 0.26 : 0.09));
        painter->save();
        painter->setClipPath(shape);
        painter->fillRect(frame.left(), frame.top(), strip, frame.height(), card.color);
        if (card.pending) // Dashed, as pending boxes are on the image.
            for (int y = frame.top() + 5; y < frame.bottom(); y += 10)
                painter->fillRect(frame.left(), y, strip, 5, theme.panel);
        painter->restore();
        painter->setPen(QPen(current ? theme.link : theme.controlBorder, current ? 2 : 1));
        painter->drawPath(shape);

        const auto ink = card.hidden || card.classHidden ? theme.disabledText : theme.text;
        const auto shownButtons = buttons(card);
        const int textLeft = frame.left() + strip + 7;
        const int textRight = areaOf(card, option.rect, metrics, shownButtons.first()).left() - 3;
        const QRect text(textLeft, frame.top() + 4, textRight - textLeft, titleHeight(metrics));
        painter->setPen(ink);
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                          metrics.elidedText(title(row), Qt::ElideRight, text.width()));

        for (const auto action : shownButtons) {
            const auto area = areaOf(card, option.rect, metrics, action);
            const bool enabled = list->available(row, action);
            const bool hover = enabled && list->hovered == Control { row, action };
            if (hover) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(theme.control);
                painter->drawRoundedRect(area, 4, 4);
            }
            drawIcon(*painter, area, card, action, !enabled ? theme.disabledText : hover ? theme.link : theme.text);
        }

        const auto field = areaOf(card, option.rect, metrics, Action::ChooseClass);
        const bool editable = list->available(row, Action::ChooseClass);
        const bool hover = editable && list->hovered == Control { row, Action::ChooseClass };
        painter->setPen(QPen(hover ? theme.link : theme.controlBorder, 1));
        painter->setBrush(editable ? theme.control : theme.disabled);
        painter->drawRoundedRect(QRectF(field).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        constexpr int swatch = 12;
        painter->drawPixmap(field.left() + 6, field.center().y() - swatch / 2 + 1,
                            colorSwatch(card.color, swatch, card.pending));
        const QRect name = field.adjusted(6 + swatch + 6, 0, -20, 0);
        painter->setPen(editable ? ink : theme.disabledText);
        painter->drawText(name, Qt::AlignVCenter | Qt::AlignLeft,
                          metrics.elidedText(card.name, Qt::ElideRight, name.width()));
        if (editable) {
            const QPointF tip(field.right() - 10, field.center().y() + 2.5);
            const QPointF arrow[] = { tip + QPointF(-4, -4), tip, tip + QPointF(4, -4) };
            painter->setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPolyline(arrow, 3);
        }
        painter->restore();
    }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option,
                   const QModelIndex &index) override
    {
        if (event->type() != QEvent::ToolTip || !index.isValid())
            return QStyledItemDelegate::helpEvent(event, view, option, index);
        const auto &card = list->cards[index.row()];
        const auto control = list->controlAt(event->pos());
        QStringList lines;
        if (control.row < 0)
            lines << card.name << title(index.row()) << tx("Double-click a box to zoom to it in the image.");
        else if (control.action == Action::ChooseClass)
            lines << card.name << actionText(card, control.action);
        else if (control.action != Action::Hide || !card.classHidden)
            lines << actionText(card, control.action);
        if (card.classHidden)
            lines << tx("This class is hidden on the image. Show it on the Labels tab.");
        QToolTip::showText(event->globalPos(), lines.join('\n'), view);
        return true;
    }

private:
    QString title(int row) const
    {
        const auto &card = list->cards[row];
        auto text = QString("#%1 · ").arg(row + 1);
        if (!card.score.isEmpty())
            text += card.score + " · ";
        return text + card.origin;
    }

    BoxCards *list;
};

BoxCards::BoxCards(QComboBox &classes)
    : classes(classes)
    , picker(new ClassPicker(viewport()))
{
    setItemDelegate(new Delegate(this));
    setUniformItemSizes(true);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setMouseTracking(true);
    picker->setObjectName("cardClass");
    picker->setFocusPolicy(Qt::NoFocus);
    picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    picker->hide();
    connect(picker, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (pickedRow.isValid() && index >= 0)
            setClass(pickedRow.row(), picker->itemData(index).toInt());
    });
}

void BoxCards::fillItem(int row)
{
    // The delegate paints the cards. The text serves screen readers and keyboard search.
    const auto &card = cards[row];
    auto *cell = item(row);
    cell->setText(card.name + "\n" + card.origin + (card.score.isEmpty() ? QString() : " · " + card.score));
    const bool dimmed = card.hidden || card.classHidden;
    cell->setForeground(dimmed ? Theme::colors().disabledText : Theme::colors().text);
    cell->setHidden(card.rejected);
}

void BoxCards::setCards(int image, const QVector<BoxCard> &values)
{
    const int position = image == shownImage ? verticalScrollBar()->value() : 0;
    shownImage = image;
    picker->hide();
    hovered = pressed = {};
    clear();
    cards = values;
    for (int row = 0; row < cards.size(); ++row) {
        addItem(QString());
        fillItem(row);
    }
    if (position > 0) {
        doItemsLayout();
        verticalScrollBar()->setValue(position);
    }
}

void BoxCards::setCard(int row, const BoxCard &value)
{
    cards[row] = value;
    fillItem(row);
    viewport()->update();
}

bool BoxCards::available(int row, Action action) const
{
    const auto &card = cards[row];
    switch (action) {
    case Action::Approve:
    case Action::Reject:
        return card.pending;
    case Action::Lock:
        return !card.pending;
    case Action::ChooseClass:
    case Action::Delete:
        return !card.locked;
    case Action::Hide:
        return !card.classHidden;
    default:
        return true;
    }
}

QRect BoxCards::controlRect(int row, Action action) const
{
    return areaOf(cards[row], visualItemRect(item(row)), fontMetrics(), action);
}

BoxCards::Control BoxCards::controlAt(const QPoint &point) const
{
    const int row = indexAt(point).row();
    if (row < 0)
        return {};
    auto actions = buttons(cards[row]);
    actions.append(Action::ChooseClass);
    for (const auto action : actions)
        if (controlRect(row, action).contains(point))
            return { row, action };
    return {};
}

QString BoxCards::actionText(const BoxCard &card, Action action)
{
    switch (action) {
    case Action::ChooseClass:
        return tx("Change class");
    case Action::Approve:
        return tx("Approve (Y)");
    case Action::Reject:
        return tx("Reject (N)");
    case Action::Lock:
        return card.locked ? tx("Unlock box") : tx("Lock box");
    case Action::Hide:
        return card.hidden ? tx("Show box") : tx("Hide box");
    case Action::Delete:
        return tx("Delete box");
    case Action::Menu:
        return tx("More actions");
    case Action::Zoom:
        return tx("Zoom to box");
    case Action::Duplicate:
        return tx("Duplicate box");
    }
    return {};
}

void BoxCards::setHovered(const Control &control)
{
    if (hovered == control)
        return;
    hovered = control;
    const bool usable = control.row >= 0 && available(control.row, control.action);
    viewport()->setCursor(usable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    viewport()->update();
}

void BoxCards::trigger(const Control &control)
{
    if (!available(control.row, control.action))
        return;
    if (control.action == Action::ChooseClass)
        chooseClass(control.row);
    else if (control.action == Action::Menu)
        showMenu(control.row, viewport()->mapToGlobal(controlRect(control.row, Action::Menu).bottomLeft()));
    else
        act(control.row, control.action);
}

void BoxCards::chooseClass(int row)
{
    pickedRow = model()->index(row, 0);
    if (picker->model() != classes.model())
        picker->setModel(classes.model());
    picker->setCurrentIndex(classes.findData(cards[row].category));
    picker->setGeometry(controlRect(row, Action::ChooseClass));
    picker->show();
    picker->showPopup();
}

void BoxCards::showMenu(int row, const QPoint &position)
{
    const auto card = cards[row];
    QMenu menu(this);
    menu.setObjectName("boxMenu");
    const auto add = [&](Action action) {
        auto *entry = menu.addAction(actionText(card, action));
        entry->setData(int(action));
        entry->setEnabled(available(row, action));
    };
    add(Action::Zoom);
    add(Action::Duplicate);
    menu.addSeparator();
    for (const auto action : buttons(card))
        if (action != Action::Menu)
            add(action);
    const QPersistentModelIndex target(model()->index(row, 0));
    const auto *chosen = menu.exec(position);
    if (chosen && target.isValid())
        act(target.row(), Action(chosen->data().toInt()));
}

void BoxCards::mousePressEvent(QMouseEvent *event)
{
    // A control acts on its own card, so pressing one does not go through the selection.
    pressed = event->button() == Qt::LeftButton ? controlAt(event->pos()) : Control();
    if (pressed.row < 0)
        QListWidget::mousePressEvent(event);
    else
        event->accept();
}

void BoxCards::mouseMoveEvent(QMouseEvent *event)
{
    setHovered(controlAt(event->pos()));
    if (pressed.row < 0)
        QListWidget::mouseMoveEvent(event);
}

void BoxCards::mouseReleaseEvent(QMouseEvent *event)
{
    if (pressed.row < 0) {
        QListWidget::mouseReleaseEvent(event);
        return;
    }
    const auto control = pressed;
    pressed = {};
    event->accept();
    if (controlAt(event->pos()) == control)
        trigger(control);
}

void BoxCards::mouseDoubleClickEvent(QMouseEvent *event)
{
    // The second click of a double click must not delete the card that has just moved under the pointer.
    if (controlAt(event->pos()).row >= 0)
        event->accept();
    else
        QListWidget::mouseDoubleClickEvent(event);
}

void BoxCards::contextMenuEvent(QContextMenuEvent *event)
{
    const bool keyboard = event->reason() == QContextMenuEvent::Keyboard;
    const int row = keyboard ? currentRow() : indexAt(event->pos()).row();
    if (row >= 0)
        showMenu(row, keyboard ? viewport()->mapToGlobal(controlRect(row, Action::Menu).bottomLeft())
                               : event->globalPos());
}

void BoxCards::leaveEvent(QEvent *event)
{
    setHovered({});
    QListWidget::leaveEvent(event);
}

void BoxCards::scrollContentsBy(int dx, int dy)
{
    picker->hide();
    QListWidget::scrollContentsBy(dx, dy);
}
