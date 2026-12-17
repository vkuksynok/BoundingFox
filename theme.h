#pragma once

#include <QColor>
#include <QString>

struct ThemeColors {
    bool dark;
    QColor window;      // Workbench and status bar background
    QColor panel;       // Header, inspector and menu bar
    QColor text;
    QColor muted;       // Section titles and secondary text
    QColor border;
    QColor soft;        // Selected list rows and hover
    QColor softText;
    QColor accent;      // Approve button, checked tools and the logo
    QColor accentText;
    QColor control;     // Inspector buttons
    QColor controlBorder;
    QColor disabled;
    QColor disabledText;
    QColor link;
    QColor stage;       // Area around the image. Dark in both themes so boxes stay readable.
    QColor stageControl;
    QColor stageText;
    QColor queueHeader;
    QColor queueHeaderText;
    QColor queueHover;
    QColor queueTile;
};

namespace Theme {
// Stored preference: "system", "light" or "dark".
QString preference();
// Apply a preference to the application style and palette and remember it.
void apply(const QString &preference);
const ThemeColors &colors();
// Style sheet for the main window using the active colors.
QString workbenchStyleSheet();
}

// Distinct default colors for class IDs, similar to the label colors in CVAT.
QColor defaultClassColor(int id);
// Readable text color for a label drawn on a class color.
QColor textOn(const QColor &background);

class QPixmap;
// Small filled square for menus, lists and buttons. A dashed outline marks pending boxes.
QPixmap colorSwatch(const QColor &color, int size = 14, bool dashed = false);
