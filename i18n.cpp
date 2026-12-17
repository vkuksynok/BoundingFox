#include "i18n.h"

#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>
#include <memory>

const QHash<QString, QString> &ukrainianTexts();

namespace {
constexpr char context[] = "BoundingFox";

// The interface is built in code, so a dictionary keyed by the English text is
// enough. It needs no Qt Linguist tools at build time.
class DictionaryTranslator final : public QTranslator {
public:
    explicit DictionaryTranslator(const QHash<QString, QString> &texts)
        : texts(texts)
    {
    }
    QString translate(const char *scope, const char *source, const char * = nullptr, int = -1) const override
    {
        if (qstrcmp(scope, context) != 0 || !source)
            return {};
        return texts.value(QString::fromUtf8(source));
    }
    bool isEmpty() const override { return texts.isEmpty(); }

private:
    const QHash<QString, QString> &texts;
};

std::unique_ptr<DictionaryTranslator> interfaceTranslator;
std::unique_ptr<QTranslator> qtTranslator;
QString current = "en";

QString resolve(const QString &preference)
{
    if (preference == "en" || preference == "uk")
        return preference;
    const auto languages = QLocale::system().uiLanguages();
    return !languages.isEmpty() && languages.first().startsWith("uk", Qt::CaseInsensitive) ? "uk" : "en";
}

std::unique_ptr<QTranslator> loadQtTranslation(const QString &language)
{
    // Standard buttons such as OK, Cancel and Save come from Qt's own catalog.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const auto installed = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#else
    const auto installed = QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#endif
    const QStringList folders { QDir(QCoreApplication::applicationDirPath()).filePath("translations"), installed };
    for (const auto &folder : folders) {
        auto translator = std::make_unique<QTranslator>();
        if (translator->load("qtbase_" + language, folder))
            return translator;
    }
    return nullptr;
}
}

QString tx(const char *source)
{
    return QCoreApplication::translate(context, source);
}

QString txDynamic(const QString &source)
{
    return interfaceTranslator ? ukrainianTexts().value(source, source) : source;
}

namespace Language {
QString preference()
{
    const auto stored = QSettings().value("language", "system").toString();
    return stored == "en" || stored == "uk" ? stored : QString("system");
}

QString active()
{
    return current;
}

void apply(const QString &choice)
{
    QSettings().setValue("language", choice);
    const auto language = resolve(choice);
    if (language == current && (language == "en" || interfaceTranslator))
        return;
    if (interfaceTranslator)
        QCoreApplication::removeTranslator(interfaceTranslator.get());
    if (qtTranslator)
        QCoreApplication::removeTranslator(qtTranslator.get());
    interfaceTranslator.reset();
    qtTranslator.reset();
    current = language;
    if (language == "uk") {
        QLocale::setDefault(QLocale(QLocale::Ukrainian, QLocale::Ukraine));
        qtTranslator = loadQtTranslation(language);
        if (qtTranslator)
            QCoreApplication::installTranslator(qtTranslator.get());
        interfaceTranslator = std::make_unique<DictionaryTranslator>(ukrainianTexts());
        QCoreApplication::installTranslator(interfaceTranslator.get());
    } else {
        // Removing the translators above already posts LanguageChange to open windows.
        QLocale::setDefault(QLocale::system());
    }
}
}
