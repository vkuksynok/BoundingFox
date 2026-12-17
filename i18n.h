#pragma once

#include <QString>

// Interface text. English source strings are translated by the active language
// and returned unchanged when no translation exists.
QString tx(const char *source);
// Translate text that was built at runtime, such as progress stages reported by the core.
QString txDynamic(const QString &source);

namespace Language {
// Stored preference: "system", "en" or "uk".
QString preference();
// The resolved interface language: "en" or "uk".
QString active();
// Install the translators for a preference and remember it. Open windows receive
// QEvent::LanguageChange and update their text.
void apply(const QString &preference);
}

// Marks a string literal stored for later translation with tx(), e.g. in an array.
#define TX_NOOP(text) text
