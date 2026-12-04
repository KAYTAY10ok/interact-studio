#include "studio.h"
#include "editor.h"
#include "workspace.h"
#include "terminal.h"
#include "customize.h"
#include "icons.h"
#include "quickopen.h"
#include "buildrun.h"
#include "catalog.h"
#include "definition.h"
#include "formatting.h"
#include "intellisense.h"
#include "languages.h"
#include "liveserver.h"
#include <algorithm>
#include <QtWidgets>
#include <QCryptographicHash>

namespace {
constexpr int layoutVersion = 1;

class StudioStyle final : public QProxyStyle {
public:
    StudioStyle() : QProxyStyle(QStringLiteral("Fusion")) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option,
                       QPainter *painter, const QWidget *widget) const override {
        if (element != PE_IndicatorTabClose) {
            QProxyStyle::drawPrimitive(element,option,painter,widget);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QPointF center = option->rect.center();
        const bool hovered = option->state & State_MouseOver;
        if (hovered) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor("#5a3251"));
            painter->drawRoundedRect(QRectF(center-QPointF(7,7),QSizeF(14,14)),3,3);
        }
        painter->setPen(QPen(hovered ? QColor("#ffb1c2") : QColor("#b4b5ce"),
                             1.15,Qt::SolidLine,Qt::RoundCap));
        painter->drawLine(center-QPointF(3,3),center+QPointF(3,3));
        painter->drawLine(center-QPointF(3,-3),center+QPointF(3,-3));
        painter->restore();
    }
};

QString projectName(const QString& path) {
    QString name = QDir(path).dirName();
    return name.isEmpty() ? path : name;
}
QString keyFor(const QString& root) {
    return "workspace/" + QCryptographicHash::hash(root.toUtf8(),QCryptographicHash::Sha256).toHex() + "/";
}
}

StudioWindow::StudioWindow(QString root) : accent(defaultStudioAccent) {
    if (!dynamic_cast<StudioStyle*>(QApplication::style()))
        QApplication::setStyle(new StudioStyle);
    resize(1200,790);
    setMinimumSize(640,400);
    setDockNestingEnabled(true);
    setWindowIcon(studioIcon(Glyph::Mark,accent));
    customize = std::make_unique<Customize>(this);
    tabs = new Editor;
    splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(tabs);
    splitter->setChildrenCollapsible(false);
    setCentralWidget(splitter);

    navigator = new Workspace;
    navDock = new QDockWidget(tr("Workspace"),this);
    navDock->setObjectName("navigatorDock");
    navDock->setWidget(navigator);
    navDock->setMinimumWidth(180);
    addDockWidget(Qt::LeftDockWidgetArea,navDock);
    termDock = new QDockWidget(tr("Console"),this);
    termDock->setObjectName("terminalDock");
    addDockWidget(Qt::BottomDockWidgetArea,termDock);
    termDock->hide();
    problemsDock = new QDockWidget(tr("Problems"),this);
    problemsDock->setObjectName("problemsDock");
    problems = new QListWidget;
    problems->setAccessibleName(tr("Language diagnostics"));
    problemsDock->setWidget(problems);
    addDockWidget(Qt::BottomDockWidgetArea, problemsDock);
    tabifyDockWidget(termDock, problemsDock);
    problemsDock->hide();
    buildActions();
    buildChrome();
    restoreLayoutDefaults();
    QSettings config;
    restoreGeometry(config.value("window/geometry").toByteArray());
    bool restored = restoreState(config.value("window/docks").toByteArray(), layoutVersion);
    setProject(std::move(root));
    languageService = new LanguageService(project,this);
    if (restored && !termDock->isHidden()) showTerminal();

    navigator->onOpen = [this](QString path){openFile(path);};
    navigator->onLive = [this](QString path){startLive(path);};
    navigator->beforeChange = [this](QString path){
        if (tabs->canChangePath(path)) return true;
        QMessageBox::information(this,tr("Unsaved files"),
            tr("Save or close the affected editors before renaming or removing this item."));
        return false;
    };
    navigator->onRenamed = [this](QString oldPath,QString newPath){tabs->pathRenamed(oldPath,newPath);};
    navigator->onRemoved = [this](QString path){tabs->pathRemoved(path);};
    navigator->onOpenLocation = [this](QString path, int line, int column){
        navigateTo(std::move(path), line - 1, column - 1);
    };
    navigator->beforeCheckout = [this]{
        if (tabs->canSwitchProjectFiles()) return true;
        QMessageBox::information(this,tr("Unsaved files"),
            tr("Save or close the modified editors before changing the working tree."));
        return false;
    };
    navigator->onCheckout = [this]{tabs->reloadWorkspaceFiles();};
    navigator->onGitHub = [](QString url){QDesktopServices::openUrl(QUrl(url));};
    navigator->onGitCommand = [this](QString program,QStringList args){
        auto *console = showTerminal();
        if (program == "gh" && args.mid(0,2) == QStringList{"auth","login"})
            console->launchInteractiveCommand(program,args);
        else
            console->launchCommand(program,args);
    };
    tabs->onCompletionRequested = [this](const LanguageSnapshot& snapshot, auto reply, bool explicitRequest){
        languageService->complete(snapshot,std::move(reply),explicitRequest);
    };
    tabs->onBufferChanged = [this](const LanguageSnapshot& snapshot){
        languageService->update(snapshot);
        if (problemsDock->isVisible() && snapshot.path == tabs->currentPath()) refreshProblems();
    };
    tabs->onBufferClosed = [this](QString path) {
        languageService->closeDocument(path);
        diagnosticResults.remove(path);
    };
    languageService->onDiagnostics = [this](QString path, int revision, QList<SemanticDiagnostic> items) {
        tabs->setDiagnostics(path,revision,items);
        diagnosticResults.insert(path,{revision,std::move(items)});
        if (problemsDock->isVisible() && path == tabs->currentPath()) refreshProblems();
    };
    languageService->onStatus = [this](QString text) {statusBar()->showMessage(text,4500);};
    connect(problems,&QListWidget::itemActivated,this,[this](QListWidgetItem* item){
        if (!item->data(Qt::UserRole).isValid()) return;
        navigateTo(item->data(Qt::UserRole).toString(),item->data(Qt::UserRole+1).toInt(),
                   item->data(Qt::UserRole+2).toInt());
    });
    connect(problemsDock,&QDockWidget::visibilityChanged,this,[this](bool visible) {
        if (visible) refreshProblems();
    });
    tabs->onAutosaveStatus = [this](QString text) {saveStatus->setText(text);};
    customize->onAutosave = [this](bool enabled,int delay){
        tabs->setAutosaveEnabled(enabled,delay);
        saveStatus->setText(enabled ? tr("Auto Save") : tr("Manual Save"));
    };
    customize->setWorkspace(project);
    tabs->setRecoveryWorkspace(project);
    customize->onAppearance = [this](QFont font,QColor color){applyAppearance(font,color);};
    customize->onRun = [this](QString program,QStringList args){showTerminal()->launchCommand(program,args);};
    customize->onExtensionsChanged = [this]{
        extensionMenu->clear();
        for (auto *action : customize->extensionActions()) extensionMenu->addAction(action);
        if (extensionMenu->isEmpty()) extensionMenu->addAction(tr("No command extensions installed"))->setEnabled(false);
        extensionMenu->addSeparator();
        extensionMenu->addAction(actions["extensions.reload"]);
    };
    customize->reload();
    tabs->onStateChanged = [this]{syncState();};
    const auto session = config.value(settingsKey+"openFiles").toStringList();
    QString last = config.value(settingsKey+"activeFile", QDir(project).filePath("README.md")).toString();
    qint64 remaining = 4 * 1024 * 1024;
    auto tryRestore = [&](const QString& path, qint64 budget) -> qint64 {
        QFileInfo file(path);
        if (!file.isFile() || !file.isReadable() || file.size() > budget ||
                file.size() > 2 * 1024 * 1024) return 0;
        return tabs->openFile(path,false) ? file.size() : 0;
    };
    const auto eager = session.mid(0,12);
    qint64 activeBudget = qBound<qint64>(0, QFileInfo(last).size(), 2 * 1024 * 1024);
    for (const auto& path : eager) {
        if (path == last) activeBudget = 0;
        remaining -= tryRestore(path,remaining-activeBudget);
    }
    if (eager.contains(last)) {
        // Re-select the matching buffer without moving its tab.
        tryRestore(last,2 * 1024 * 1024);
    } else tryRestore(last,remaining);
    if (!tabs->count()) tabs->newFile();
    if (!last.isEmpty() && tabs->currentPath() == last && config.contains(settingsKey+"activePosition")) {
        auto *view = tabs->currentText();
        auto cursor = view->textCursor();
        cursor.setPosition(qBound(0,config.value(settingsKey+"activePosition").toInt(),
                                  view->document()->characterCount()-1));
        view->setTextCursor(cursor);
    }
    if (config.value("window/split",false).toBool()) toggleSplit();
    splitter->restoreState(config.value("window/editorSizes").toByteArray());
    syncState();
    if (tabs->hasRecoverableDrafts()) {
        statusBar()->showMessage(tr("Recoverable edits found. Choose File → Restore drafts…"),8000);
    }
}

StudioWindow::~StudioWindow() {
    tabs->onStateChanged = {};
    tabs->onCompletionRequested = {};
    tabs->onBufferChanged = {};
    tabs->onBufferClosed = {};
    tabs->onAutosaveStatus = {};
    languageService->onDiagnostics = {};
    languageService->onStatus = {};
    delete languageService;
    // The dock and its children outlive C++ member fields during QWidget teardown.
    for (auto *object : findChildren<QObject*>()) disconnect(object,nullptr,this,nullptr);
}

QAction* StudioWindow::command(QString id,QString title,QString shortcut,std::function<void()> fn) {
    auto *a = new QAction(title,this);
    a->setObjectName(id);
    addAction(a);
    connect(a,&QAction::triggered,this,[fn]{fn();});
    actions.insert(id,a);
    customize->bind(id,a,shortcut);
    return a;
}

void StudioWindow::buildActions() {
    command("file.new",tr("New file"),"Ctrl+N",[this]{tabs->newFile();});
    command("file.open",tr("Open file…"),"Ctrl+O",[this]{
        const auto paths = QFileDialog::getOpenFileNames(this,tr("Open files"),project);
        for (const auto& p : paths) openFile(p);
    });
    command("file.quickOpen",tr("Quick open file…"),"Ctrl+P",[this]{
        quickOpenFile(this,project,[this](QString path,int line,int column){
            if (line > 0) navigateTo(std::move(path),line - 1,column - 1);
            else openFile(std::move(path));
        });
    });
#ifdef Q_OS_MACOS
    const QString suggestKey = "Ctrl+I";
    const QString replaceKey = "Ctrl+Alt+F";
#else
    const QString suggestKey = "Ctrl+Space";
    const QString replaceKey = "Ctrl+H";
#endif
    command("edit.complete",tr("Show suggestions"),suggestKey,[this]{tabs->completeWord();});
    command("file.folder",tr("Open workspace…"),"Ctrl+Shift+O",[this]{chooseProject();});
    command("file.recentWorkspace",tr("Open recent workspace…"),"",[this]{chooseRecentProject();});
    command("file.save",tr("Save file"),"Ctrl+S",[this]{tabs->save();});
    command("file.saveAs",tr("Save as…"),"Ctrl+Shift+S",[this]{tabs->saveAs();});
    command("file.restoreDrafts",tr("Restore drafts…"),"",[this]{tabs->showRecovery();});
    command("file.close",tr("Close editor"),"Ctrl+W",[this]{tabs->closeCurrent();});
#ifdef Q_OS_MACOS
    command("app.quit",tr("Quit Interact Studio"),"Ctrl+Q",[]{QApplication::closeAllWindows();});
#else
    command("app.quit",tr("Close window"),"Ctrl+Q",[this]{close();});
#endif
    command("edit.find",tr("Find in file"),"Ctrl+F",[this]{tabs->findText();});
    command("edit.replace",tr("Replace in file"),replaceKey,[this]{tabs->replaceText();});
    command("edit.findNext",tr("Find next"),"F3",[this]{tabs->nextMatch();});
    command("edit.findPrevious",tr("Find previous"),"Shift+F3",[this]{tabs->nextMatch(true);});
    command("edit.duplicateLine",tr("Duplicate line"),"Shift+Alt+Down",[this]{tabs->duplicateLine();});
    command("edit.deleteLine",tr("Delete line"),"Ctrl+Shift+K",[this]{tabs->deleteLine();});
    command("edit.toggleLineComment",tr("Toggle line comment"),"Ctrl+/",[this]{tabs->toggleLineComment();});
    command("edit.goto",tr("Go to line…"),"Ctrl+G",[this]{tabs->goToLine();});
    command("edit.definition",tr("Go to definition"),"F12",[this]{findDefinition();});
    command("edit.signature",tr("Show signature help"),"Ctrl+Shift+Space",[this]{showSignature();});
    command("edit.format",tr("Format document"),"Shift+Alt+F",[this]{
        auto *view = tabs->activeText();
        formatDocument(this,view,tabs->currentPath(),[this](QString text){statusBar()->showMessage(text,5500);});
    });
    command("view.files",tr("Explorer"),"Ctrl+Shift+E",[this]{selectSidebar("view.files");});
    command("view.search",tr("Search workspace"),"Ctrl+Shift+F",[this]{selectSidebar("view.search");});
    command("view.git",tr("Source control"),"Ctrl+Shift+G",[this]{selectSidebar("view.git");});
    command("view.problems",tr("Show problems"),"Ctrl+Shift+M",[this]{showProblems();});
    command("view.sidebar",tr("Toggle sidebar"),"Ctrl+B",[this]{navDock->setVisible(navDock->isHidden());});
    command("view.split",tr("Split editor"),"Ctrl+\\",[this]{toggleSplit();});
    command("view.reset",tr("Restore default layout"),"",[this]{restoreLayoutDefaults();});
    command("view.saveLayout",tr("Save named layout…"),"",[this]{saveLayout();});
    command("view.loadLayout",tr("Load named layout…"),"",[this]{loadLayout();});
    command("terminal.local",tr("New local terminal"),"Ctrl+Shift+`",[this]{showTerminal()->launchShell();});
    command("terminal.toggle",tr("Toggle terminal"),"Ctrl+`",[this]{
        if (!termDock->isHidden()) termDock->hide();
        else if (!terminal) showTerminal()->launchShell();
        else showTerminal();
    });
    command("connect.github",tr("GitHub repository details (gh)"),"",[this]{showTerminal()->launchGitHub();});
    command("connect.remoteRefs",tr("List remote branches and tags"),"",[this]{
        showTerminal()->launchCommand("git",{"ls-remote","--heads","--tags","origin"});
    });
    command("connect.docker",tr("Docker container…"),"",[this]{showTerminal()->launchDocker();});
    command("connect.wsl",tr("WSL shell"),"",[this]{showTerminal()->launchWsl();});
    command("connect.ssh",tr("SSH host or VM…"),"",[this]{showTerminal()->launchSsh();});
    command("task.run",tr("Run workspace task…"),"Ctrl+Return",[this]{runTask();});
    command("task.test",tr("Run project tests…"),"",[this]{runTask(true);});
    command("task.runFile",tr("Build and run current file"),"F5",[this]{runCurrentFile();});
    command("live.start",tr("Open with Live Server"),"",[this]{startLive();});
    command("live.copyUrl",tr("Copy Live Server URL"),"",[this]{
        if (live && live->isRunning()) {
            QApplication::clipboard()->setText(live->url().toString(QUrl::FullyEncoded));
            statusBar()->showMessage(tr("Live Server URL copied"),2200);
        }
    })->setEnabled(false);
    command("live.stop",tr("Stop Live Server"),"",[this]{stopLive();})->setEnabled(false);
    command("app.palette",tr("Command palette"),"Ctrl+Shift+P",[this]{showPalette();});
    command("app.preferences",tr("Preferences…"),"Ctrl+,",[this]{customize->configure();});
    command("app.reloadSettings",tr("Reload settings from disk"),"",[this]{customize->reload();});
    command("extensions.catalog",tr("Browse extensions…"),"",[this]{
        showExtensionCatalog(this,[this]{customize->reload();});
    });
    command("extensions.reload",tr("Reload command extensions"),"",[this]{
        customize->reload(); statusBar()->showMessage(tr("Extension commands reloaded"),2200);
    });
}

void StudioWindow::buildChrome() {
    header = new QWidget(this);
    header->setObjectName("topbar");
    auto *top = new QHBoxLayout(header);
    top->setContentsMargins(13,0,14,0);
    top->setSpacing(9);
    logo = new QLabel;
    logo->setObjectName("brandMark");
    logo->setFixedSize(34,34);
    logo->setAlignment(Qt::AlignCenter);
    logo->setPixmap(studioIcon(Glyph::Mark,accent).pixmap(22,22));
    top->addWidget(logo);
    auto *brand = new QLabel("Interact Studio");
    brand->setObjectName("brand");
    top->addWidget(brand);
    auto *menus = new QMenuBar(header);
#ifdef Q_OS_MACOS
    menus->setNativeMenuBar(true);
    actions["app.preferences"]->setMenuRole(QAction::PreferencesRole);
    actions["app.quit"]->setMenuRole(QAction::QuitRole);
#else
    menus->setNativeMenuBar(false);
#endif
    auto menu = [&](QString title,QStringList ids){
        auto *m = menus->addMenu(title);
        for (const auto& id : ids) if (id.isEmpty()) m->addSeparator(); else m->addAction(actions[id]);
        return m;
    };
    menu(tr("&File"),{"file.new","file.quickOpen","file.open","file.folder","file.recentWorkspace","",
                       "file.save","file.saveAs","file.restoreDrafts","file.close","","app.quit"});
    menu(tr("&Edit"),{"edit.find","edit.replace","edit.findNext","edit.findPrevious","",
                       "edit.duplicateLine","edit.deleteLine","edit.toggleLineComment","edit.format","",
                       "edit.goto","edit.definition","edit.complete","edit.signature","",
                       "app.preferences","app.reloadSettings"});
    menu(tr("&View"),{"app.palette","view.files","view.search","view.git","view.problems","","view.split","view.sidebar","terminal.toggle","","view.saveLayout","view.loadLayout","view.reset"});
    menu(tr("&Run"),{"task.runFile","task.run","task.test","live.start","live.copyUrl","live.stop","","terminal.local","connect.remoteRefs","connect.github","connect.docker","connect.wsl","connect.ssh"});
    extensionMenu = menus->addMenu(tr("E&xtensions"));
    top->addWidget(menus);
    top->addStretch();
    paletteButton = new QToolButton;
    paletteButton->setObjectName("paletteButton");
    actions["app.palette"]->setIcon(studioIcon(Glyph::Command,QColor("#c7a4ff")));
    paletteButton->setDefaultAction(actions["app.palette"]);
    paletteButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    top->addWidget(paletteButton);
    header->setFixedHeight(54);
    setMenuWidget(header);

    auto *bar = new QToolBar(tr("Activity"));
    bar->setObjectName("activityRail");
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setOrientation(Qt::Vertical);
    bar->setFixedWidth(53);
    addToolBar(Qt::LeftToolBarArea,bar);
    auto railButton = [&](QString id, Glyph glyph, QColor tint, bool tab = false) {
        auto *b = new QToolButton;
        b->setObjectName("railItem");
        actions[id]->setIcon(studioIcon(glyph,tint));
        b->setDefaultAction(actions[id]);
        b->setAccessibleName(actions[id]->text());
        b->setIconSize(QSize(21,21));
        b->setFixedSize(45,42);
        b->setProperty("selected",tab && id==sidebarMode);
        rail[id]=b;
        bar->addWidget(b);
        return b;
    };
    railButton("view.files",Glyph::Files,QColor("#c4a2ff"),true);
    railButton("view.search",Glyph::Search,QColor("#74dcfb"),true);
    railButton("view.git",Glyph::Branch,QColor("#ff8fa7"),true);
    railButton("terminal.toggle",Glyph::Console,QColor("#8fe9b6"));
    auto *plug = new QToolButton;
    plug->setObjectName("railItem");
    plug->setFixedSize(45,42);
    plug->setIcon(studioIcon(Glyph::Plug,QColor("#8ab6ff")));
    plug->setIconSize(QSize(21,21));
    plug->setAccessibleName(tr("Connections")); plug->setToolTip(tr("Connections"));
    auto *connections = new QMenu(plug);
    for (const auto& id : {"connect.ssh","connect.docker","connect.wsl","connect.remoteRefs","connect.github"})
        connections->addAction(actions[id]);
    plug->setMenu(connections); plug->setPopupMode(QToolButton::InstantPopup); bar->addWidget(plug);
    auto *spring = new QWidget; spring->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Expanding); bar->addWidget(spring);
    railButton("app.preferences",Glyph::Settings,QColor("#b6b8d5"));

    // A compact project strip sits above the editors even when both docks are hidden.
    auto *strip = new QToolBar(tr("Editor tools"));
    strip->setObjectName("projectStrip"); strip->setMovable(false);
    addToolBar(Qt::TopToolBarArea,strip);
    projectButton = new QToolButton;
    projectButton->setObjectName("projectButton");
    projectButton->setAccessibleName(tr("Open workspace"));
    connect(projectButton,&QToolButton::clicked,actions["file.folder"],&QAction::trigger);
    projectButton->setIcon(studioIcon(Glyph::Folder,accent));
    projectButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    strip->addWidget(projectButton);
    location = new QLabel; location->setObjectName("location"); strip->addWidget(location);
    auto *spacer = new QWidget; spacer->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    strip->addWidget(spacer);
    auto *runButton = new QToolButton;
    runButton->setObjectName("runButton");
    actions["task.run"]->setIcon(studioIcon(Glyph::Play,QColor("#91eeb6")));
    actions["task.run"]->setIconText(tr("Run"));
    runButton->setDefaultAction(actions["task.run"]);
    runButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    strip->addWidget(runButton);
    auto *splitButton = new QToolButton;
    actions["view.split"]->setIcon(studioIcon(Glyph::Split,QColor("#8ab6ff")));
    splitButton->setDefaultAction(actions["view.split"]);
    strip->addWidget(splitButton);

    statusBar()->setSizeGripEnabled(false);
    saveStatus = new QLabel;
    saveStatus->setObjectName("saveStatus");
    saveStatus->setTextFormat(Qt::PlainText);
    statusBar()->addWidget(saveStatus);
    position = new QLabel; language = new QLabel;
    statusBar()->addPermanentWidget(language); statusBar()->addPermanentWidget(position);
    liveButton = new QToolButton;
    liveButton->setObjectName("liveStatus");
    connect(liveButton,&QToolButton::clicked,this,[this]{
        if (live && live->isRunning()) stopLive();
        else startLive();
    });
    statusBar()->addPermanentWidget(liveButton);
    updateLiveControls();

    connect(navDock,&QDockWidget::visibilityChanged,this,[this](bool visible){
        for (auto id : {"view.files","view.search","view.git"}) {
            auto *button = rail.value(id);
            button->setProperty("selected",visible && sidebarMode==id);
            button->style()->unpolish(button); button->style()->polish(button);
        }
    });
}

void StudioWindow::selectSidebar(const QString& mode) {
    sidebarMode = mode;
    if (mode=="view.search") navigator->showSearch();
    else if (mode=="view.git") navigator->showGit();
    else navigator->showFiles();
    navDock->show(); navDock->raise();
    for (auto id : {"view.files","view.search","view.git"}) {
        auto *button = rail[id];
        button->setProperty("selected",mode==id);
        button->style()->unpolish(button); button->style()->polish(button);
    }
}

Terminal* StudioWindow::showTerminal() {
    if (!terminal) {
        terminal = new Terminal;
        terminal->setWorkspace(project);
        termDock->setWidget(terminal);
    }
    termDock->show(); termDock->raise();
    return terminal;
}

void StudioWindow::toggleSplit() {
    if (second) {
        delete second;
        second = nullptr;
        if (tabs->currentText()) tabs->currentText()->setFocus();
        return;
    }
    if (!tabs->currentText()) tabs->newFile();
    second = tabs->createSplitView();
    second->setObjectName("splitEditor");
    second->setLineWrapMode(QPlainTextEdit::NoWrap);
    second->setFont(codeFont);
    second->setDocument(tabs->currentText()->document());
    second->setTextCursor(tabs->currentText()->textCursor());
    second->setTabStopDistance(tabs->currentText()->tabStopDistance());
    splitter->addWidget(second);
    splitter->setSizes({width()/2,width()/2});
    connect(second,&QPlainTextEdit::cursorPositionChanged,this,[this]{syncState();});
}

void StudioWindow::syncState() {
    auto *text = tabs->currentText();
    const QString path = tabs->currentPath();
    if (second && !text) { delete second; second = nullptr; }
    if (second && text && second->document()!=text->document()) {
        second->setDocument(text->document());
        second->setTextCursor(text->textCursor());
    }
    const QString relative = path.isEmpty() ? tr("Untitled") : QDir(project).relativeFilePath(path);
    const QString label = text ? relative : tr("Workspace");
    if (location->toolTip()!=label || location->text().isEmpty()) {
        location->setText("  /  " + QFontMetrics(location->font()).elidedText(label,Qt::ElideMiddle,350));
        location->setToolTip(label);
    }
    auto *focused = second && second->hasFocus() ? second : text;
    const QString coordinates = focused ? tr("Ln %1    Col %2").arg(focused->textCursor().blockNumber()+1)
                 .arg(focused->textCursor().positionInBlock()+1) : QString();
    if (position->text()!=coordinates) position->setText(coordinates);
    const QString format = text ? editorLanguage(path) + "    ·    UTF-8" : QString();
    if (language->text()!=format) language->setText(format);
    QString title = (path.isEmpty()?label:QFileInfo(path).fileName()) +
            (text && text->document()->isModified()?" *":"") + "   —   " + projectName(project) + "   ·   Interact Studio";
    if (windowTitle()!=title) setWindowTitle(title);
    if (problemsDock->isVisible() && displayedProblemsPath != path) refreshProblems();
}

void StudioWindow::setProject(QString path) {
    project = QFileInfo(path).canonicalFilePath();
    if (project.isEmpty()) project = QDir::currentPath();
    settingsKey = keyFor(project);
    navigator->setRoot(project);
    projectButton->setText(projectName(project));
    projectButton->setToolTip(project);
    if (terminal) terminal->setWorkspace(project);
    QSettings config;
    auto recent = config.value("workspace/recent").toStringList();
    recent.removeAll(project);
    recent.prepend(project);
    config.setValue("workspace/recent",QStringList(recent.mid(0,12)));
}

void StudioWindow::chooseProject() {
    openWorkspace(QFileDialog::getExistingDirectory(this,tr("Open workspace"),project));
}

void StudioWindow::chooseRecentProject() {
    QStringList folders;
    const auto recent = QSettings().value("workspace/recent").toStringList();
    for (const auto& path : recent) {
        if (path != project && QFileInfo(path).isDir()) folders.append(QDir::toNativeSeparators(path));
    }
    if (folders.isEmpty()) {
        statusBar()->showMessage(tr("No other recent workspaces"),3500);
        return;
    }
    bool accepted = false;
    const QString path = QInputDialog::getItem(this,tr("Open recent workspace"),tr("Workspace"),
                                               folders,0,false,&accepted);
    if (accepted) openWorkspace(QDir::fromNativeSeparators(path));
}

void StudioWindow::openWorkspace(const QString& path) {
    const auto root = QFileInfo(path).canonicalFilePath();
    if (root.isEmpty() || root == project || !QFileInfo(root).isDir()) return;
    for (auto *top : QApplication::topLevelWidgets()) {
        auto *window = dynamic_cast<StudioWindow*>(top);
        if (!window || !window->isVisible() || window->project != root) continue;
        if (window->isMinimized()) window->showNormal();
        window->raise();
        window->activateWindow();
        return;
    }
    // Separate windows keep unsaved documents and existing PTYs attached to their workspace.
    auto *window = new StudioWindow(root);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
}

bool StudioWindow::openFile(QString path) { return tabs->openFile(std::move(path)); }

void StudioWindow::rememberWorkspace() {
    QSettings config;
    config.setValue("window/geometry",saveGeometry());
    config.setValue("window/docks",saveState(layoutVersion));
    config.setValue("window/split",second!=nullptr);
    config.setValue("window/editorSizes", splitter->saveState());
    config.setValue(settingsKey+"openFiles",tabs->openPaths());
    config.setValue(settingsKey+"activeFile",tabs->currentPath());
    if (auto *view = tabs->activeText()) config.setValue(settingsKey+"activePosition",view->textCursor().position());
    else config.remove(settingsKey+"activePosition");
}

void StudioWindow::closeEvent(QCloseEvent* event) {
    if (navigator->gitOperationInProgress()) {
        statusBar()->showMessage(tr("Wait for the Git operation to finish before closing"),4000);
        event->ignore();
        return;
    }
    if (!tabs->confirmCloseAll()) { event->ignore(); return; }
    rememberWorkspace();
    QMainWindow::closeEvent(event);
}

void StudioWindow::restoreLayoutDefaults() {
    navDock->setFloating(false);
    termDock->setFloating(false);
    addDockWidget(Qt::LeftDockWidgetArea,navDock);
    addDockWidget(Qt::BottomDockWidgetArea,termDock);
    problemsDock->setFloating(false);
    addDockWidget(Qt::BottomDockWidgetArea,problemsDock);
    tabifyDockWidget(termDock,problemsDock);
    resizeDocks({navDock},{240},Qt::Horizontal);
    resizeDocks({termDock},{230},Qt::Vertical);
    termDock->hide();
    problemsDock->hide();
    if (second) toggleSplit();
    selectSidebar("view.files");
}

void StudioWindow::showPalette() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Command palette"));
    dialog.setObjectName("commandPalette");
    dialog.setMinimumWidth(420);
    auto *column = new QVBoxLayout(&dialog);
    column->setContentsMargins(14,14,14,14);
    column->setSpacing(9);
    auto *filter = new QLineEdit;
    filter->setPlaceholderText(tr("Find a command…"));
    filter->setAccessibleName(tr("Filter commands"));
    filter->setClearButtonEnabled(true);
    auto *list = new QTreeWidget;
    list->setAccessibleName(tr("Available commands"));
    list->setColumnCount(2);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0,QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
    column->addWidget(filter);
    column->addWidget(list);
    QList<QAction*> available = actions.values();
    available.append(customize->extensionActions());
    std::sort(available.begin(),available.end(),[](QAction* a,QAction* b){return a->text()<b->text();});
    auto populate = [&]{
        list->clear();
        const auto query = filter->text().trimmed();
        const auto words = query.split(' ',Qt::SkipEmptyParts);
        int firstGroup = 0;
        for (int i=0;i<available.size();++i) {
            auto *action = available[i];
            const QString label = QString(action->text()).remove('&');
            const QString haystack = label+" "+action->objectName();
            if (!action->isEnabled() || !std::all_of(words.begin(),words.end(),[&](const auto& word){
                return haystack.contains(word,Qt::CaseInsensitive);
            })) continue;
            const auto key = action->shortcut().toString(QKeySequence::NativeText);
            auto *item = new QTreeWidgetItem({label,key});
            item->setData(0,Qt::UserRole,i);
            item->setForeground(1,QColor("#a9aac8"));
            item->setTextAlignment(1,Qt::AlignRight | Qt::AlignVCenter);
            if (label.startsWith(query,Qt::CaseInsensitive)) list->insertTopLevelItem(firstGroup++,item);
            else list->addTopLevelItem(item);
        }
        list->setCurrentItem(list->topLevelItem(0));
    };
    connect(filter,&QLineEdit::textChanged,&dialog,populate);
    connect(filter,&QLineEdit::returnPressed,&dialog,[&dialog,list]{
        if (list->currentItem()) dialog.accept();
    });
    connect(list,&QTreeWidget::itemActivated,&dialog,&QDialog::accept);
    for (int step : {-1,1}) {
        auto *key = new QShortcut(QKeySequence(step>0 ? Qt::Key_Down : Qt::Key_Up),filter);
        key->setContext(Qt::WidgetShortcut);
        connect(key,&QShortcut::activated,&dialog,[list,step]{
            if (!list->topLevelItemCount()) return;
            const int row = list->indexOfTopLevelItem(list->currentItem());
            list->setCurrentItem(list->topLevelItem(qBound(0,row+step,list->topLevelItemCount()-1)));
        });
    }
    populate(); dialog.resize(560,410); filter->setFocus();
    if (dialog.exec()==QDialog::Accepted && list->currentItem())
        available[list->currentItem()->data(0,Qt::UserRole).toInt()]->trigger();
}

void StudioWindow::runTask(bool tests) {
    QSettings config;
    const QString key = settingsKey+(tests?"testTask":"task");
    QString previous = config.value(key).toString();
    if (previous.isEmpty()) {
        QDir dir(project);
        if (tests) {
            if (dir.exists("Cargo.toml")) previous = "cargo test";
            else if (dir.exists("package.json")) previous = "npm test";
            else if (dir.exists("go.mod")) previous = "go test ./...";
            else if (dir.exists("pytest.ini") || dir.exists("pyproject.toml")) previous = "python -m pytest";
            else if (dir.exists("Makefile")) previous = "make test";
        } else {
            if (dir.exists("Makefile")) previous="make";
            else if (dir.exists("Cargo.toml")) previous="cargo run";
            else if (dir.exists("package.json")) previous="npm run build";
        }
    }
    bool ok = false;
    const QString line = QInputDialog::getText(this, tests ? tr("Run project tests") : tr("Run workspace task"),
                tr("Program and arguments in %1").arg(projectName(project)),QLineEdit::Normal,previous,&ok);
    if (!ok || line.trimmed().isEmpty()) return;
    QStringList args = QProcess::splitCommand(line);
    if (args.isEmpty()) return;
    config.setValue(key,line);
    const auto program = args.takeFirst();
    showTerminal()->launchCommand(program,args);
}

void StudioWindow::runCurrentFile() {
    auto *view = tabs->currentText();
    if (!view) return;
    if ((tabs->currentPath().isEmpty() || view->document()->isModified()) && !tabs->save()) return;
    buildAndRun(this, project, tabs->currentPath(), [this](QString program, QStringList args) {
        showTerminal()->launchCommand(program,args);
    });
}

void StudioWindow::startLive(QString path) {
    if (path.isEmpty()) {
        const auto file = tabs->currentPath();
        const auto suffix = QFileInfo(file).suffix().toLower();
        if (suffix == "html" || suffix == "htm") {
            const QString relative = QDir(project).relativeFilePath(file);
            if (!QDir::isAbsolutePath(relative) && !relative.startsWith("../")) path = file;
        }
        if (path.isEmpty()) path = project;
    }
    if (!live) live = new LiveServer(this);
    const auto url = live->start(project,path);
    updateLiveControls();
    if (url.isEmpty()) {
        QMessageBox::information(this,tr("Live Server"),live->errorString());
        return;
    }
    if (QDesktopServices::openUrl(url))
        statusBar()->showMessage(tr("Live Server · %1").arg(url.toDisplayString()),5000);
    else
        statusBar()->showMessage(tr("Browser unavailable. Use “Copy Live Server URL” in the Run menu."),6500);
}

void StudioWindow::stopLive() {
    if (live) live->stop();
    updateLiveControls();
    statusBar()->showMessage(tr("Live Server stopped"),2400);
}

void StudioWindow::updateLiveControls() {
    const bool running = live && live->isRunning();
    liveButton->setProperty("running",running);
    liveButton->style()->unpolish(liveButton);
    liveButton->style()->polish(liveButton);
    liveButton->setText(running ? tr("Stop Live") : tr("Go Live"));
    liveButton->setToolTip(running ? tr("Stop Live Server: %1").arg(live->url().toDisplayString()) :
                                    tr("Open a local HTML preview"));
    actions["live.copyUrl"]->setEnabled(running);
    actions["live.stop"]->setEnabled(running);
}

void StudioWindow::navigateTo(QString path, int line, int column) {
    if (!openFile(std::move(path))) return;
    auto *view = tabs->currentText();
    const auto block = view->document()->findBlockByNumber(line);
    if (!block.isValid()) return;
    QTextCursor cursor(block);
    cursor.setPosition(block.position() + qBound(0,column,block.length() - 1));
    view->setTextCursor(cursor);
    view->centerCursor();
}

void StudioWindow::findDefinition() {
    auto *view = tabs->currentText();
    if (!view || tabs->currentPath().isEmpty()) {
        statusBar()->showMessage(tr("Save the current file before using Go to definition"),3500);
        return;
    }
    if (second && second->hasFocus()) view = second;
    const auto cursor = view->textCursor();
    goToDefinition(this, project, tabs->currentPath(), view->toPlainText(),
                   cursor.blockNumber(), cursor.positionInBlock(),
                   [this](QString path, int line, int column) { navigateTo(path,line,column); });
}

void StudioWindow::refreshProblems() {
    const auto path = tabs->currentPath();
    displayedProblemsPath = path;
    problems->clear();
    const auto *view = tabs->currentText();
    if (!view || path.isEmpty()) {
        problems->addItem(tr("Open a C, C++ or Rust file to analyze it."));
        return;
    }
    const auto state = diagnosticResults.constFind(path);
    if (state == diagnosticResults.cend() || state->first != view->document()->revision()) {
        problems->addItem(tr("Waiting for diagnostics for the active file."));
        return;
    }
    if (state->second.isEmpty()) {
        problems->addItem(tr("No problems reported for this file."));
        return;
    }
    for (const auto &diagnostic : state->second) {
        const QString preview = diagnostic.message.simplified();
        const QString level = diagnostic.severity == 1 ? tr("Error") :
            diagnostic.severity == 2 ? tr("Warning") : tr("Note");
        auto *item = new QListWidgetItem(tr("%1 · %2:%3   %4")
            .arg(level).arg(diagnostic.startLine+1).arg(diagnostic.startColumn+1).arg(preview),problems);
        item->setForeground(diagnostic.severity == 1 ? QColor("#ff93a8") :
                            diagnostic.severity == 2 ? QColor("#f2cb86") : QColor("#9cbdff"));
        item->setToolTip(diagnostic.message);
        item->setData(Qt::UserRole,path);
        item->setData(Qt::UserRole+1,diagnostic.startLine);
        item->setData(Qt::UserRole+2,diagnostic.startColumn);
    }
}

void StudioWindow::showProblems() {
    problemsDock->show();
    problemsDock->raise();
    refreshProblems();
    languageService->analyze(tabs->currentSnapshot());
}

void StudioWindow::showSignature() {
    const auto snapshot = tabs->currentSnapshot();
    if (snapshot.path.isEmpty()) return;
    languageService->signature(snapshot,[this,snapshot](QString label) {
        auto *view = second && second->hasFocus() ? second : tabs->currentText();
        if (label.isEmpty() || !view || tabs->currentPath() != snapshot.path ||
                view->document()->revision() != snapshot.revision) return;
        const auto cursor = view->textCursor();
        if (cursor.blockNumber() != snapshot.line || cursor.positionInBlock() != snapshot.column) return;
        QToolTip::showText(view->mapToGlobal(view->cursorRect().bottomLeft()),
                           QString("<pre>%1</pre>").arg(label.toHtmlEscaped()), view);
    });
}

void StudioWindow::saveLayout() {
    bool ok;
    const auto name = QInputDialog::getText(this,tr("Save layout"),tr("Layout name"),
                                           QLineEdit::Normal,{},&ok).trimmed();
    if (!ok || name.isEmpty()) return;
    QSettings settings;
    settings.beginGroup("layouts");
    const QString entry = QString::fromLatin1(name.toUtf8().toHex());
    if (settings.contains(entry) && QMessageBox::question(this,tr("Save layout"),
            tr("Replace layout %1?").arg(name.toHtmlEscaped())) != QMessageBox::Yes) return;
    QVariantMap layout;
    layout["docks"] = saveState(layoutVersion);
    layout["split"] = second != nullptr;
    layout["sizes"] = splitter->saveState();
    settings.setValue(entry,layout);
    settings.sync();
    statusBar()->showMessage(settings.status() == QSettings::NoError ?
                             tr("Layout saved") : tr("Could not save layout"),2600);
}

void StudioWindow::loadLayout() {
    QSettings settings;
    settings.beginGroup("layouts");
    QStringList names;
    for (const auto& key : settings.childKeys()) names << QString::fromUtf8(QByteArray::fromHex(key.toLatin1()));
    if (names.isEmpty()) {
        statusBar()->showMessage(tr("No named layouts saved"),2600);
        return;
    }
    names.sort(Qt::CaseInsensitive);
    bool ok;
    const auto name = QInputDialog::getItem(this,tr("Load layout"),tr("Layout"),names,0,false,&ok);
    if (!ok) return;
    const auto layout = settings.value(QString::fromLatin1(name.toUtf8().toHex())).toMap();
    if (!restoreState(layout.value("docks").toByteArray(),layoutVersion)) {
        statusBar()->showMessage(tr("Could not restore layout"),2600);
        return;
    }
    if (!termDock->isHidden()) showTerminal();
    if (layout.value("split").toBool() != (second!=nullptr)) toggleSplit();
    splitter->restoreState(layout.value("sizes").toByteArray());
}

void StudioWindow::applyAppearance(QFont font, QColor color) {
    accent = color;
    codeFont = font;
    QPalette palette;
    const QColor ink("#e3e5f7"), surface("#151424"), panel("#1b1a2d");
    palette.setColor(QPalette::Window,panel);
    palette.setColor(QPalette::WindowText,ink);
    palette.setColor(QPalette::Base,surface);
    palette.setColor(QPalette::AlternateBase,QColor("#222037"));
    palette.setColor(QPalette::Text,ink);
    palette.setColor(QPalette::Button,panel);
    palette.setColor(QPalette::ButtonText,ink);
    palette.setColor(QPalette::Light,QColor("#4b4469"));
    palette.setColor(QPalette::Midlight,QColor("#36314e"));
    palette.setColor(QPalette::Mid,QColor("#302b45"));
    palette.setColor(QPalette::Dark,QColor("#26233a"));
    palette.setColor(QPalette::Shadow,QColor("#100f1c"));
    palette.setColor(QPalette::Highlight,QColor("#41356c"));
    palette.setColor(QPalette::HighlightedText,Qt::white);
    palette.setColor(QPalette::ToolTipBase,panel);
    palette.setColor(QPalette::ToolTipText,ink);
    palette.setColor(QPalette::Link,QColor("#88c7ff"));
    palette.setColor(QPalette::Disabled,QPalette::Text,QColor("#81839f"));
    palette.setColor(QPalette::Disabled,QPalette::ButtonText,QColor("#81839f"));
    QApplication::setPalette(palette);
    setPalette(palette);
    logo->setPixmap(studioIcon(Glyph::Mark,accent).pixmap(22,22));
    projectButton->setIcon(studioIcon(Glyph::Folder,accent));
    setWindowIcon(studioIcon(Glyph::Mark,accent));
    setStyleSheet(QString(R"QSS(
        QMainWindow {background:#151424;}
        QDialog {background:#1b1a2d;color:#e3e5f7;}
        QWidget#topbar {
            background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #25203e,stop:0.59 #1c1b2f,stop:1 #181c32);
            border-bottom:1px solid #383351;
        }
        QLabel#brandMark {background:#332750;border:1px solid #5e4789;border-radius:9px;}
        QLabel#brand {font-size:16px;font-weight:600;color:#f2eeff;padding-right:9px;}
        QMenuBar {background:transparent;color:#c1c2dd;spacing:1px;}
        QMenuBar::item {background:transparent;padding:5px 7px;border-radius:4px;}
        QMenuBar::item:selected,QMenu::item:selected {background:#383154;color:#faf6ff;}
        QMenu {background:#222037;color:#eeeafa;border:1px solid #4c4269;padding:5px;}
        QMenu::item {padding:6px 28px 6px 12px;}
        QMenu::item:disabled {color:#83849f;}
        QMenu::separator {background:#393451;height:1px;margin:4px 6px;}
        QToolBar {spacing:2px;border:0;background:#1b1a2d;}
        QToolBar#activityRail {padding:7px 3px;background:#19182b;border-right:1px solid #34304b;}
        QToolBar#projectStrip {padding:5px 11px;border-bottom:1px solid #34304b;}
        QToolButton,QPushButton {padding:5px 8px;border:1px solid transparent;border-radius:5px;color:#dddff5;}
        QPushButton {background:#28243f;border-color:#403758;}
        QToolButton:hover,QPushButton:hover {background:#312950;color:#f8f5ff;}
        QToolButton:pressed,QPushButton:pressed,QToolButton:checked {background:#3c315e;}
        QToolButton:disabled,QPushButton:disabled {color:#8485a1;}
        QToolButton:focus,QPushButton:focus {border-color:%1;}
        QToolButton#railItem {border:1px solid transparent;border-radius:8px;}
        QToolButton#railItem[selected="true"] {border-color:#594483;border-left:3px solid %1;background:#302647;}
        QToolButton#railItem::menu-indicator {image:none;}
        QToolButton#paletteButton {border:1px solid #584779;background:#302747;padding:6px 12px;color:#f2eaff;}
        QToolButton#paletteButton:hover {border-color:%1;background:#3c305a;}
        QToolButton#projectButton {font-weight:600;color:#ebe0ff;}
        QToolButton#runButton {color:#9cf0bb;padding-left:7px;padding-right:9px;}
        QLabel#location {color:#a3a6c5;}
        QLabel#workspaceSection {color:#cab9f2;font-size:11px;}
        QLabel#workspaceName,QLabel#gitBranchSummary {color:#e3def7;font-weight:600;padding:2px 0;}
        QDockWidget {color:#c5c1df;}
        QDockWidget::title {background:#202037;color:#c5c1df;padding:6px 9px;border-bottom:1px solid #37324f;}
        QDockWidget::close-button,QDockWidget::float-button {border-radius:4px;}
        QDockWidget::close-button:hover,QDockWidget::float-button:hover {background:#393154;}
        QMainWindow::separator,QSplitter::handle {background:#34304b;width:3px;height:3px;}
        QMainWindow::separator:hover,QSplitter::handle:hover {background:%1;}
        QTreeView,QListWidget,QTableWidget {
            background:#171629;color:#e3e5f7;border:0;outline:0;
            selection-background-color:#41356c;selection-color:#ffffff;
        }
        QTreeView::item {height:25px;}
        QListWidget::item {padding:4px;}
        QTreeView::item:hover,QListWidget::item:hover {background:#27233f;}
        QTreeView::item:selected,QListWidget::item:selected {background:#41356c;}
        QPlainTextEdit {background:#151424;color:#e3e5f7;border:0;selection-background-color:#4a3b78;}
        QLineEdit,QComboBox,QSpinBox {
            background:#151424;color:#e3e5f7;border:1px solid #474060;border-radius:5px;padding:5px 7px;
            selection-background-color:#4a3b78;
        }
        QLineEdit:focus,QComboBox:focus,QSpinBox:focus {border-color:%1;}
        QDialog#commandPalette QLineEdit {font-size:15px;padding:9px 11px;}
        QDialog#commandPalette QTreeWidget {border:1px solid #3a3454;border-radius:6px;}
        QDialog#commandPalette QTreeWidget::item {height:32px;padding:0 9px;}
        QWidget#editorFind {background:#201c35;border-bottom:1px solid #3a3454;}
        QLabel#editorFindStatus {color:#afb0cf;}
        QTabWidget::pane,QTabBar::base {border:0;background:#1b1a2d;}
        QTabBar::tab {background:#1d1c30;color:#aaaac9;border-right:1px solid #302d45;
            padding:8px 11px;border-top:2px solid transparent;}
        QTabBar::tab:hover {background:#29223f;color:#eee9ff;}
        QTabBar::tab:selected {background:#151424;color:#f1ebff;border-top-color:%1;}
        QStatusBar {background:#1d1b32;border-top:1px solid #3b3354;color:#c9c5e3;}
        QStatusBar::item {border:0;}
        QStatusBar QLabel {font-size:11px;color:#bbbddd;padding:2px 8px;}
        QLabel#saveStatus {color:#c1acf1;}
        QToolButton#liveStatus {color:#8ae9da;font-size:11px;padding:2px 8px;}
        QToolButton#liveStatus[running="true"] {color:#a4f5b0;background:#263a39;}
        QScrollBar:vertical {background:transparent;width:10px;margin:0;}
        QScrollBar:horizontal {background:transparent;height:10px;margin:0;}
        QScrollBar::handle {background:#453e61;border-radius:4px;min-height:19px;min-width:19px;}
        QScrollBar::handle:hover {background:#675786;}
        QScrollBar::add-line,QScrollBar::sub-line {width:0;height:0;}
        QScrollBar::add-page,QScrollBar::sub-page {background:transparent;}
    )QSS").arg(color.name()) + "\n" + customize->userStyleSheet());
    tabs->setEditorFont(font);
    if (second) second->setFont(font);
}
