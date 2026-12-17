#include "editor.h"
#include "dataset.h"
#include "i18n.h"
#include <QApplication>
#include <QFileInfo>
#include <stdexcept>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("BoundingFox");
    app.setOrganizationName("BoundingFox");
    try {
        const auto args = app.arguments();
        if (args.size() == 4 && (args[1] == "--import" || args[1] == "--import-upright")) {
            Dataset::create(args[3], args[2], { }, args[1] == "--import-upright");
            return 0;
        }
        if (args.size() >= 4 && args[1] == "--export") {
            ExportOptions options;
            for (int i = 4; i < args.size(); ++i) {
                if (args[i] == "--by-video")
                    options.splitByVideo = true;
                else if (args[i] == "--remap")
                    options.remapIds = true;
                else if (args[i] == "--reviewed")
                    options.reviewedOnly = true;
                else if (args[i] == "--verify" && i + 1 < args.size()) {
                    options.requireValidation = true;
                    options.verifyPython = args[++i];
                } else if ((args[i] == "--val" || args[i] == "--test") && i + 1 < args.size()) {
                    bool ok;
                    const bool val = args[i] == "--val";
                    const int share = args[++i].toInt(&ok);
                    if (!ok || share < 0 || share >= 100)
                        throw std::runtime_error("Specify a whole percentage from 0 to 99.");
                    (val ? options.validation : options.test) = share;
                } else
                    throw std::runtime_error("Invalid export option.");
            }
            if (!QFileInfo(args[2]).isFile())
                throw std::runtime_error("Project database does not exist.");
            qInfo("%s", qPrintable(Dataset(args[2]).exportTo(args[3], { }, options)));
            return 0;
        }
        // Before the window is built so that its first text is already in the chosen language.
        Language::apply(Language::preference());
        auto window = createEditor(args.size() == 2 ? args[1] : QString());
        window->show();
        return app.exec();
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
