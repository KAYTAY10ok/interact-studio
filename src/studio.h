#pragma once
#include "intellisense.h"
#include <QMainWindow>
#include <QFont>
#include <QHash>
#include <functional>
#include <memory>

class Customize;
class Editor;
class LiveServer;
class Terminal;
class Workspace;
class QAction;
class QDockWidget;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QToolButton;
class QSplitter;
class QMenu;
class QWidget;

class StudioWindow final : public QMainWindow {
public:
    explicit StudioWindow(QString root);
    ~StudioWindow() override;
    bool openFile(QString path);
    Editor* editor() const { return tabs; }
    QString workspacePath() const { return project; }

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QString project, settingsKey;
    Editor *tabs;
    Workspace *navigator;
    Terminal *terminal = nullptr;
    LiveServer *live = nullptr;
    LanguageService *languageService;
    QDockWidget *navDock, *termDock, *problemsDock;
    QListWidget *problems;
    QSplitter *splitter;
    QPlainTextEdit *second = nullptr;
    QWidget *header;
    QToolButton *projectButton, *paletteButton, *liveButton;
    QLabel *location, *position, *language, *logo, *saveStatus;
    QMenu *extensionMenu;
    QHash<QString, QAction*> actions;
    QHash<QString, QToolButton*> rail;
    QHash<QString, QPair<int,QList<SemanticDiagnostic>>> diagnosticResults;
    QString displayedProblemsPath;
    QString sidebarMode = "view.files";
    QColor accent;
    QFont codeFont;
    std::unique_ptr<Customize> customize;

    void buildChrome();
    void buildActions();
    void selectSidebar(const QString& mode);
    Terminal* showTerminal();
    void toggleSplit();
    void syncState();
    void applyAppearance(QFont font, QColor color);
    void setProject(QString path);
    void openWorkspace(const QString& path);
    void chooseProject();
    void chooseRecentProject();
    void rememberWorkspace();
    void showPalette();
    void runTask(bool tests = false);
    void runCurrentFile();
    void startLive(QString path = {});
    void stopLive();
    void updateLiveControls();
    void navigateTo(QString path, int line, int column);
    void findDefinition();
    void showProblems();
    void showSignature();
    void refreshProblems();
    void saveLayout();
    void loadLayout();
    void restoreLayoutDefaults();
    QAction* command(QString id, QString title, QString shortcut, std::function<void()> fn);
};
