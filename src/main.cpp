#include "studio.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QTextStream>

#ifdef Q_OS_MACOS
#include <QFile>
#include <QFileOpenEvent>
#include <utility>

namespace {
void addMacToolPaths()
{
    auto paths = qEnvironmentVariable("PATH").split(':', Qt::SkipEmptyParts);
    const auto bundledTools = QCoreApplication::applicationDirPath();
    if (QFileInfo(bundledTools + "/rg").isExecutable())
        paths.prepend(bundledTools);
    const auto home = QDir::homePath();
    paths << home + "/.local/bin" << home + "/.cargo/bin";
#if defined(Q_PROCESSOR_ARM)
    paths << "/opt/homebrew/bin" << "/usr/local/bin";
#else
    paths << "/usr/local/bin" << "/opt/homebrew/bin";
#endif
    paths << "/opt/local/bin" << "/usr/bin" << "/bin" << "/usr/sbin" << "/sbin";
    paths.removeDuplicates();
    qputenv("PATH", QFile::encodeName(paths.join(':')));
}

class StudioApplication final : public QApplication {
public:
    using QApplication::QApplication;

    QStringList takePendingPaths() { return std::exchange(pendingPaths, {}); }

    void openWindow(const QString &root, const QStringList &files = {})
    {
        const auto canonical = QFileInfo(root).canonicalFilePath();
        StudioWindow *window = nullptr;
        for (auto *widget : topLevelWidgets()) {
            auto *candidate = dynamic_cast<StudioWindow *>(widget);
            if (candidate && candidate->isVisible() && candidate->workspacePath() == canonical) {
                window = candidate;
                break;
            }
        }
        if (!window) {
            window = new StudioWindow(root);
            window->setAttribute(Qt::WA_DeleteOnClose);
        }
        for (const auto &file : files) window->openFile(file);
        if (window->isMinimized()) window->showNormal();
        else window->show();
        window->raise();
        window->activateWindow();
        startup = false;
    }

protected:
    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::FileOpen) return QApplication::event(event);
        const QFileInfo info(static_cast<QFileOpenEvent *>(event)->file());
        if (!info.isFile() && !info.isDir()) return false;
        const auto path = info.absoluteFilePath();
        if (startup) {
            pendingPaths << path;
        } else if (info.isDir()) {
            openWindow(path);
        } else if (auto *window = dynamic_cast<StudioWindow *>(activeWindow())) {
            window->openFile(path);
        } else {
            openWindow(info.absolutePath(), {path});
        }
        return true;
    }

private:
    bool startup = true;
    QStringList pendingPaths;
};
}
#endif

int main(int argc, char** argv) {
#ifdef Q_OS_MACOS
    StudioApplication app(argc, argv);
    addMacToolPaths();
#else
    QApplication app(argc, argv);
#endif
    app.setApplicationName("Interact Studio");
    app.setOrganizationName("InteractStudio");
    app.setApplicationVersion(QStringLiteral(INTERACT_STUDIO_VERSION));
    app.setStyle("Fusion");

    QCommandLineParser parser;
    parser.setApplicationDescription("Interact Studio | Native code workspace");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("paths", "Workspace directory and/or UTF-8 source files.", "[paths...]");
    parser.process(app);

    QString root;
    QStringList files;
    for (const QString& arg : parser.positionalArguments()) {
        QFileInfo info(arg);
        if (!info.exists() || (!info.isFile() && !info.isDir())) {
            QTextStream(stderr) << "Path unavailable: " << arg << '\n';
            return 2;
        }
        if (info.isDir()) {
            if (!root.isEmpty()) {
                QTextStream(stderr) << "Choose one workspace directory.\n";
                return 2;
            }
            root = info.absoluteFilePath();
        } else files << info.absoluteFilePath();
    }
#ifdef Q_OS_MACOS
    // Finder can deliver open-file events before the first window is created.
    app.processEvents();
    QStringList folders;
    for (const auto &path : app.takePendingPaths()) {
        if (QFileInfo(path).isDir()) folders << path;
        else if (!files.contains(path)) files << path;
    }
    if (root.isEmpty() && !folders.isEmpty()) root = folders.takeFirst();
    auto defaultRoot = QDir::currentPath();
    if (defaultRoot == "/") defaultRoot = QDir::homePath();
    if (root.isEmpty()) root = files.isEmpty() ? defaultRoot : QFileInfo(files.first()).absolutePath();
    app.openWindow(root, files);
    for (const auto &folder : folders) if (folder != root) app.openWindow(folder);
#else
    if (root.isEmpty()) root = files.isEmpty() ? QDir::currentPath() : QFileInfo(files.first()).absolutePath();
    StudioWindow window(root);
    for (const QString& path : files) window.openFile(path);
    window.show();
#endif
    return app.exec();
}
