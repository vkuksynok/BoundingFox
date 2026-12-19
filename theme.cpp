#include "theme.h"

#include <QApplication>
#include <QPainter>
#include <QPixmap>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <array>
#include <cmath>

namespace {
const ThemeColors light {
    false,
    QColor("#f6f7f3"), QColor("#ffffff"), QColor("#26382c"), QColor("#546459"), QColor("#d5dcd5"),
    QColor("#e1eedc"), QColor("#215d41"), QColor("#c3ef8c"), QColor("#22351c"), QColor("#ffffff"),
    QColor("#cbd5cd"), QColor("#f0f2ed"), QColor("#68746c"), QColor("#356338"), QColor("#202924"),
    QColor("#35423a"), QColor("#d2dbd3"), QColor("#e2ebe4"), QColor("#244633"), QColor("#edf1eb"),
    QColor("#344139"),
};

const ThemeColors dark {
    true,
    QColor("#1b211e"), QColor("#232a26"), QColor("#dfe8e1"), QColor("#93a398"), QColor("#36413a"),
    QColor("#2f3d33"), QColor("#cdeec0"), QColor("#9ccf6c"), QColor("#14230f"), QColor("#29312c"),
    QColor("#3d4a42"), QColor("#262d29"), QColor("#6f7b73"), QColor("#a8d98a"), QColor("#151a17"),
    QColor("#2f3a33"), QColor("#c9d4cb"), QColor("#29342d"), QColor("#cfe3d3"), QColor("#263029"),
    QColor("#344139"),
};

const ThemeColors *active = &light;

QString originalStyle()
{
    static const QString name =
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
        QApplication::style()->name();
#else
        QApplication::style()->objectName();
#endif
    return name;
}

bool systemIsDark()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    return false;
#endif
}

QPalette darkPalette()
{
    QPalette palette;
    const QColor text("#dfe8e1"), muted("#6f7b73");
    palette.setColor(QPalette::Window, QColor("#232a26"));
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, QColor("#1b211e"));
    palette.setColor(QPalette::AlternateBase, QColor("#262e29"));
    palette.setColor(QPalette::ToolTipBase, QColor("#2c3530"));
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::PlaceholderText, QColor("#7d8a81"));
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::Button, QColor("#2c3530"));
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::BrightText, QColor("#ff8a80"));
    palette.setColor(QPalette::Light, QColor("#3a453e"));
    palette.setColor(QPalette::Midlight, QColor("#323c35"));
    palette.setColor(QPalette::Mid, QColor("#2a322d"));
    palette.setColor(QPalette::Dark, QColor("#151a17"));
    palette.setColor(QPalette::Shadow, QColor("#0b0e0c"));
    palette.setColor(QPalette::Highlight, QColor("#4f7f45"));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::Link, QColor("#a8d98a"));
    palette.setColor(QPalette::LinkVisited, QColor("#c7b3f0"));
    for (const auto role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText })
        palette.setColor(QPalette::Disabled, role, muted);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor("#36413a"));
    return palette;
}
}

namespace Theme {
QString preference()
{
    const auto stored = QSettings().value("theme", "system").toString();
    return stored == "light" || stored == "dark" ? stored : QString("system");
}

void apply(const QString &choice)
{
    QSettings().setValue("theme", choice);
    const auto style = originalStyle();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Follow the system first to read its scheme, then pin an explicit choice so that
    // the window frame and native dialogs match.
    auto *hints = QGuiApplication::styleHints();
    hints->unsetColorScheme();
#endif
    const bool useDark = choice == "dark" || (choice == "system" && systemIsDark());
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (choice != "system")
        hints->setColorScheme(useDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#endif
    active = useDark ? &dark : &light;
    // The native Windows styles draw light controls whatever the palette. Fusion follows it.
    const auto wanted = useDark ? QString("fusion") : style;
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    const auto present = QApplication::style()->name();
#else
    const auto present = QApplication::style()->objectName();
#endif
    if (present.compare(wanted, Qt::CaseInsensitive) != 0)
        if (auto *created = QStyleFactory::create(wanted))
            QApplication::setStyle(created);
    // An empty palette resolves to the platform palette, as before themes existed.
    // The style's standardPalette() would bring back the old gray Windows colors.
    QApplication::setPalette(useDark ? darkPalette() : QPalette());
}

const ThemeColors &colors()
{
    return *active;
}

QString workbenchStyleSheet()
{
    const auto &c = *active;
    QString sheet = R"(
        #workbench, QStatusBar { background: @window; color: @text; }
        #workbench QLabel, QStatusBar QLabel { color: @text; }
        #header, #inspector { background: @panel; }
        #header { border-bottom: 1px solid @border; }
        #brand { font-weight: bold; }
        #workbench #mark { color: @accentText; background: @accent; font-size: 19px; border-radius: 6px; }
        #sectionTitle { color: @muted; font-size: 11px; font-weight: bold; }
        QSplitter::handle { background: @border; }
        #imageQueue, #boxList, #classVisibility { background: transparent; color: @text; border: none; outline: none; }
        #classVisibility::item { padding: 5px 3px; }
        #classVisibility::item:selected { background: @soft; color: @softText; border-radius: 4px; }
        #inspectorTabs::pane { border: none; border-top: 1px solid @border; }
        #inspectorTabs QTabBar::tab { background: transparent; color: @muted; padding: 6px 12px; border: none;
                                      border-bottom: 2px solid transparent; font-weight: bold; }
        #inspectorTabs QTabBar::tab:selected { color: @text; border-bottom: 2px solid @link; }
        #inspectorTabs QTabBar::tab:hover { color: @text; }
        QMenuBar, QMenuBar::item { background: @panel; color: @text; }
        QMenuBar::item { padding: 5px 9px; }
        QMenuBar::item:selected { background: @soft; }
        #canvasStage { background: @stage; }
        #canvasStage QLabel { color: @stageText; }
        #canvasStage QToolButton, #canvasStage QPushButton { padding: 5px 9px; color: #eef4ef; background: @stageControl; border: none; border-radius: 4px; }
        #canvasStage QToolButton:checked { color: #1d3322; background: #c4dfa7; }
        #canvasStage #hiddenClasses { color: #2b2105; background: #ffd465; font-weight: bold; }
        #canvasStage #hiddenClasses:hover { background: #ffe08f; }
        #groupSeparator { background: @controlBorder; }
        #inspector QToolButton { padding: 7px 5px; color: @text; background: @control; border: 1px solid @controlBorder; border-radius: 5px; }
        #inspector QToolButton:hover { border-color: @link; }
        #inspector #addClass { padding: 2px 6px; background: @soft; font-size: 18px; font-weight: bold; }
        #inspector #addClass:hover { background: @accent; color: @accentText; }
        #inspector #approve { background: @accent; color: @accentText; }
        #inspector QToolButton:disabled { background: @disabled; color: @disabledText; }
        #inspector QToolButton:checked { background: @accent; color: @accentText; }
        #quickClasses QToolButton { padding: 4px 5px; }
        #quickClasses QToolButton:hover { background: @soft; }
        #quickClasses QToolButton:checked { color: @accentText; background: @accent; border-color: @link; font-weight: bold; }
        #quickClasses #editQuickClasses, #inspector #labelsShowAll, #inspector #labelsHideAll
            { border: none; background: transparent; padding: 2px 4px; color: @link; }
        #quickClasses #editQuickClasses:hover, #inspector #labelsShowAll:hover, #inspector #labelsHideAll:hover
            { background: @soft; }
        #projectPath { color: @muted; }
    )";
    const std::array<std::pair<const char *, QColor>, 20> values { {
        { "@window", c.window }, { "@panel", c.panel }, { "@text", c.text }, { "@muted", c.muted },
        { "@border", c.border }, { "@softText", c.softText }, { "@soft", c.soft },
        { "@accentText", c.accentText }, { "@accent", c.accent }, { "@controlBorder", c.controlBorder },
        { "@control", c.control }, { "@disabledText", c.disabledText }, { "@disabled", c.disabled },
        { "@link", c.link }, { "@stageControl", c.stageControl }, { "@stageText", c.stageText },
        { "@stage", c.stage }, { "@queueHeader", c.queueHeader }, { "@queueHover", c.queueHover },
        { "@queueTile", c.queueTile },
    } };
    // Longer names come first so that @softText is not replaced as @soft + "Text".
    for (const auto &[name, color] : values)
        sheet.replace(QLatin1String(name), color.name());
    return sheet;
}
}

QColor defaultClassColor(int id)
{
    // Neighboring IDs get clearly different hues.
    static const std::array<const char *, 20> palette { "#fa3253", "#33ddff", "#fafa37", "#b83df5", "#83e070",
                                                        "#ff6037", "#3d6af5", "#ff007c", "#34d1b7", "#b5651d",
                                                        "#8c78f0", "#ddff33", "#5986b3", "#e3a7f7", "#24b353",
                                                        "#f59331", "#2a7dd1", "#aaf0d1", "#cc3366", "#00a0b0" };
    if (id >= 0 && id < int(palette.size()))
        return QColor(palette[size_t(id)]);
    // Beyond the palette, step the hue by the golden angle so that colors do not repeat, and
    // alternate saturation and brightness to separate IDs with similar hues.
    const double hue = std::fmod(0.11 + qAbs(id) * 0.6180339887498949, 1.0);
    const double saturation = id % 2 ? 0.55 : 0.85;
    const double value = (id / 2) % 2 ? 0.80 : 0.97;
    return QColor::fromHsvF(float(hue), float(saturation), float(value));
}

QColor textOn(const QColor &background)
{
    return background.lightnessF() > 0.55 ? QColor("#111111") : QColor(Qt::white);
}

QPixmap colorSwatch(const QColor &color, int size, bool dashed)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    if (dashed) {
        QPen pen(color, 2, Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
    } else {
        painter.setPen(QPen(color.darker(140), 1));
        painter.setBrush(color);
    }
    painter.drawRoundedRect(QRectF(1, 1, size - 2, size - 2), 3, 3);
    return pixmap;
}
