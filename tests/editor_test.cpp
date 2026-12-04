#include "editor.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QCompleter>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <cstdlib>

namespace {
int fail(const char *message) {
    qCritical() << message;
    return 1;
}

// The test must dismiss the intended modal, using its actual Cancel button.
void cancelNextDialog(const QString &prompt, bool &seen) {
    QTimer::singleShot(0, [prompt, &seen] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (box && box->text().startsWith(prompt) && box->button(QMessageBox::Cancel)) {
            seen = true;
            box->button(QMessageBox::Cancel)->click();
        }
    });
}

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

void key(QWidget *widget, int code, const QString &text = {}) {
    QKeyEvent event(QEvent::KeyPress,code,Qt::NoModifier,text);
    QApplication::sendEvent(widget,&event);
}

bool await(const std::function<bool()> &condition) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition() && elapsed.elapsed() < 4000) {
        QApplication::processEvents();
        QThread::msleep(10);
    }
    return condition();
}

int searchAndLineEditing(const QTemporaryDir &dir) {
    const QString path = dir.filePath("search.py");
    const QString original = "alpha ALPHA alphabet\nitem-12 item-34\n";
    QWidget window;
    QHBoxLayout layout(&window);
    auto *editor = new Editor(&window);
    layout.addWidget(editor);
    if (!writeFile(path, original.toUtf8()) || !editor->openFile(path))
        return fail("Unable to open search fixture");
    auto *view = editor->currentText();
    auto *split = editor->createSplitView(&window);
    split->setDocument(view->document());
    layout.addWidget(split);
    window.show();
    window.activateWindow();
    split->setFocus();
    QApplication::processEvents();

    editor->findText();
    auto *query = editor->findChild<QLineEdit *>("editorFindQuery");
    auto *status = editor->findChild<QLabel *>("editorFindStatus");
    if (!query || !status || !query->hasFocus()) return fail("Find did not open its inline field");
    query->setText("alpha");
    if (!await([&]{ return split->textCursor().selectedText() == "alpha"; }) ||
        split->textCursor().selectionStart() != 0 || view->textCursor().hasSelection())
        return fail("Search selected a result in the wrong split");
    editor->nextMatch();
    if (split->textCursor().selectedText() != "ALPHA") return fail("Find next skipped a case-insensitive match");
    editor->nextMatch(true);
    if (split->textCursor().selectionStart() != 0) return fail("Find previous did not return to the first match");

    auto checkbox = [&](const QString &name) -> QCheckBox * {
        for (auto *option : editor->findChildren<QCheckBox *>())
            if (option->accessibleName() == name) return option;
        return nullptr;
    };
    auto *caseOption = checkbox("Match case");
    auto *wordOption = checkbox("Match whole word");
    auto *regexOption = checkbox("Use regular expression");
    if (!caseOption || !wordOption || !regexOption) return fail("Search options are unavailable");
    caseOption->setChecked(true);
    wordOption->setChecked(true);
    editor->nextMatch(true);
    if (split->textCursor().selectionStart() != 0) return fail("Case or whole-word matching was ignored");
    wordOption->setChecked(false);
    regexOption->setChecked(true);
    query->setText("(");
    if (status->text() != "Invalid expression") return fail("An invalid regular expression had no feedback");

    editor->replaceText();
    auto *replacement = editor->findChild<QLineEdit *>("editorReplaceQuery");
    if (!replacement || !replacement->isVisible()) return fail("Replace did not open its text field");
    auto button = [&](const QString &name) -> QToolButton * {
        for (auto *control : editor->findChildren<QToolButton *>())
            if (control->accessibleName() == name) return control;
        return nullptr;
    };
    auto *replaceOne = button("Replace current match");
    auto *replaceAll = button("Replace all matches");
    auto *close = button("Close find");
    if (!replaceOne || !replaceAll || !close) return fail("Replace controls are unavailable");
    query->setText("([a-z]+)-(\\d+)");
    replacement->setText("$2:$1");
    replaceOne->click();
    if (view->toPlainText() != "alpha ALPHA alphabet\n12:item item-34\n" ||
        split->textCursor().selectedText() != "item-34") return fail("Replace did not use captures or advance");
    view->undo();
    replaceAll->click();
    if (view->toPlainText() != "alpha ALPHA alphabet\n12:item 34:item\n")
        return fail("Replace all did not apply the original matches");
    view->undo();
    if (view->toPlainText() != original) return fail("Undo did not restore all replacements in one step");
    query->setText("^");
    replacement->setText("#");
    replaceAll->click();
    if (view->toPlainText() != "#alpha ALPHA alphabet\n#item-12 item-34\n#")
        return fail("Replace all did not handle zero-width matches safely");
    view->undo();
    close->click();
    if (!split->hasFocus()) return fail("Closing search did not restore focus to the active split");

    const QString code = "    first\n        second\nthird";
    view->setPlainText(code);
    auto cursor = split->textCursor();
    cursor.setPosition(view->document()->findBlockByNumber(2).position());
    cursor.setPosition(0, QTextCursor::KeepAnchor);
    split->setTextCursor(cursor);
    editor->duplicateLine();
    if (view->toPlainText() != "    first\n        second\n" + code ||
        split->textCursor().position() >= split->textCursor().anchor())
        return fail("Duplicate line lost a word, added an extra line or reversed the selection");
    editor->deleteLine();
    if (view->toPlainText() != code) return fail("Delete line removed the wrong lines");
    cursor = split->textCursor();
    cursor.setPosition(0);
    cursor.setPosition(view->document()->findBlockByNumber(2).position(), QTextCursor::KeepAnchor);
    split->setTextCursor(cursor);
    editor->toggleLineComment();
    if (view->toPlainText() != "    # first\n    #     second\nthird")
        return fail("The Python comment command did not align and limit the commented lines");
    editor->toggleLineComment();
    if (view->toPlainText() != code) return fail("Toggling comments twice changed the original indentation");
    key(split, Qt::Key_Tab, "\t");
    if (view->toPlainText() != "        first\n            second\nthird")
        return fail("Tab replaced a selection instead of indenting whole lines");
    key(split, Qt::Key_Backtab);
    if (view->toPlainText() != code) return fail("Backtab did not remove one level of indentation");
    return 0;
}

int autosaveAndRecovery(const QTemporaryDir &dir) {
    const auto workspace = dir.filePath("recovery-project");
    if (!QDir().mkpath(workspace)) return fail("Unable to create recovery workspace");
    qputenv("XDG_DATA_HOME",QFile::encodeName(dir.filePath("private-data")));
    const auto file = workspace + "/auto.cpp";
    const QByteArray original = QByteArray::fromHex("efbbbf") + "// v1\r\n";
    if (!writeFile(file,original)) return fail("Unable to create auto-save test file");
    {
        Editor writer;
        writer.setRecoveryWorkspace(workspace);
        writer.setAutosaveEnabled(true,200);
        if (!writer.openFile(file)) return fail("Unable to open auto-save test file");
        auto *text = writer.currentText();
        text->moveCursor(QTextCursor::End);
        text->insertPlainText("// v2\n");
        if (!await([&] { return !text->document()->isModified(); }) ||
            readFile(file) != original + "// v2\r\n" || writer.hasRecoverableDrafts())
            return fail("Auto-save lost the encoding, line endings or modified state");
        QString status;
        writer.onAutosaveStatus = [&](QString message) { status = message; };
        text->insertPlainText("// unsaved");
        if (!writeFile(file,"external") || !await([&] { return status.contains("paused"); }) ||
            readFile(file) != "external" || !text->document()->isModified() ||
            QApplication::activeModalWidget() || !writer.hasRecoverableDrafts())
            return fail("Auto-save did not preserve an external change and its recovery copy");
    }
    {
        Editor reader;
        reader.setRecoveryWorkspace(workspace);
        reader.setAutosaveEnabled(true,200);
        if (!reader.hasRecoverableDrafts()) return fail("The recovery copy did not survive closing the editor");
        QTimer::singleShot(0, [] {
            if (auto *prompt = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                prompt->accept();
        });
        reader.showRecovery();
        if (!reader.currentText() || !reader.currentPath().isEmpty() ||
            !reader.currentText()->toPlainText().endsWith("// unsaved") ||
            !reader.currentText()->document()->isModified() || readFile(file) != "external")
            return fail("Recovering a conflict changed the original file or failed to expose edits");
        bool closeSeen = false;
        QTimer::singleShot(0, [&] {
            if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                closeSeen = true;
                prompt->button(QMessageBox::Discard)->click();
            }
        });
        reader.closeCurrent();
        if (!closeSeen || reader.hasRecoverableDrafts()) return fail("Discarding a recovered tab left a draft behind");
    }
    {
        Editor untitled;
        untitled.setRecoveryWorkspace(workspace);
        untitled.newFile();
        untitled.currentText()->setPlainText("untitled after a crash");
        untitled.currentText()->document()->setModified(true);
        if (!await([&] { return untitled.hasRecoverableDrafts(); }))
            return fail("An untitled buffer did not get a recovery copy");
    }
    {
        Editor restart;
        restart.setRecoveryWorkspace(workspace);
        QTimer::singleShot(0, [] {
            if (auto *prompt = qobject_cast<QDialog *>(QApplication::activeModalWidget())) prompt->accept();
        });
        restart.showRecovery();
        if (!restart.currentText() || restart.currentText()->toPlainText() != "untitled after a crash")
            return fail("An untitled recovery copy could not be restored");
        auto *text = restart.currentText();
        text->document()->setModified(false);
    }
    return 0;
}
}

int main(int argc, char **argv) {
    // These tests drive Qt dialog buttons directly, including on macOS.
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
#ifdef Q_OS_MAC
    QStandardPaths::setTestModeEnabled(true);
#endif
    QTimer::singleShot(18000, [] {
        qCritical() << "Editor test timed out in a modal dialog";
        std::_Exit(2);
    });

    QTemporaryDir dir;
    if (!dir.isValid()) return fail("Unable to create fixture directory");
    Editor editor;
    const QString path = dir.filePath("fixture.cpp");
    const QByteArray original = QByteArray::fromHex("efbbbf") + QStringLiteral("// é\u00a0x\r\n").toUtf8();
    const QString binaryPath = dir.filePath("replaced.cpp");
    if (!writeFile(binaryPath, QByteArray::fromHex("7f454c4600")) ||
        editor.openFile(binaryPath, false) || editor.count() != 0)
        return fail("Quiet startup restore accepted a binary file or opened a tab for it");

    if (!writeFile(path, original) || !editor.openFile(path)) return fail("Unable to open UTF-8 fixture");
    auto *view = editor.currentText();
    if (view->fontMetrics().horizontalAdvance('i') != view->fontMetrics().horizontalAdvance('m'))
        return fail("Default editor font is proportional");
    view->moveCursor(QTextCursor::End);
    view->insertPlainText("int main() {}");
    if (!editor.save() || readFile(path) != original + "int main() {}")
        return fail("Saving modified the BOM, UTF-8 text, or line endings");

    view->insertPlainText("// edits");
    if (!writeFile(path, "external change")) return fail("Unable to simulate external write");
    bool conflictSeen = false;
    cancelNextDialog("Replace the current disk version of ", conflictSeen);
    if (editor.save() || !conflictSeen || readFile(path) != "external change" || !view->document()->isModified())
        return fail("Cancelling a conflict lost the external change or unsaved edits");

    bool closeSeen = false;
    cancelNextDialog("Save changes to ", closeSeen);
    editor.closeCurrent();
    if (!closeSeen || editor.count() != 1 || editor.currentText() != view)
        return fail("Cancelling close lost the dirty tab");

    editor.newFile();
    view = editor.currentText();
    view->insertPlainText("openWorkspace\nopenWorks");
    editor.completeWord();
    auto *completion = view->findChild<QCompleter *>();
    if (!completion || completion->completionCount() != 1 || completion->currentCompletion() != "openWorkspace")
        return fail("Completion did not find the nearby identifier");
    QMetaObject::invokeMethod(completion, "activated", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("openWorkspace")));
    if (view->toPlainText() != "openWorkspace\nopenWorkspace") return fail("Completion replaced the wrong text");
    if (editor.openPaths() != QStringList{path}) return fail("Open paths should include only named tabs");

    editor.resize(700,420);
    editor.show();
    editor.activateWindow();
    QApplication::processEvents();
    const QString script = dir.filePath("indent.py");
    if (!writeFile(script,"if ready: # comment") || !editor.openFile(script))
        return fail("Unable to open Python fixture");
    view = editor.currentText();
    view->moveCursor(QTextCursor::End);
    key(view,Qt::Key_Return,"\r");
    if (view->toPlainText() != "if ready: # comment\n    ")
        return fail("Python auto-indent did not recognize the colon before a comment");
    key(view,Qt::Key_R,"r");
    key(view,Qt::Key_E,"e");
    key(view,Qt::Key_T,"t");
    QEventLoop debounce;
    QTimer::singleShot(260,&debounce,&QEventLoop::quit);
    debounce.exec();
    completion = view->findChild<QCompleter *>();
    if (!completion || !completion->popup()->isVisible() || completion->currentCompletion() != "return")
        return fail("Typing did not automatically offer a language keyword");
    key(completion->popup(),Qt::Key_Tab,"\t");
    if (view->toPlainText() != "if ready: # comment\n    return")
        return fail("Tab did not accept the selected keyword");
    view->undo();
    if (view->toPlainText() != "if ready: # comment\n    ret")
        return fail("Undo did not revert only the completed word");

    auto *split = editor.createSplitView(&editor);
    split->setDocument(view->document());
    split->moveCursor(QTextCursor::End);
    key(split,Qt::Key_Return,"\r");
    if (view->toPlainText() != "if ready: # comment\n    ret\n    ")
        return fail("The split editor changed or lost its language indentation");
    delete split;

    const auto braces = dir.filePath("braces.cpp");
    if (!writeFile(braces,"int main() { }") || !editor.openFile(braces))
        return fail("Unable to open bracket fixture");
    view = editor.currentText();
    auto cursor = view->textCursor();
    cursor.setPosition(12);
    view->setTextCursor(cursor);
    key(view,Qt::Key_Return,"\r");
    if (view->toPlainText() != "int main() {\n    \n}" || view->textCursor().positionInBlock() != 4)
        return fail("Auto-indent did not keep the paired closing brace aligned");

    const QString folder = dir.filePath("web");
    const QString moved = dir.filePath("site");
    const QString page = folder + "/index.html";
    if (!QDir().mkpath(folder) || !writeFile(page,"ht") || !editor.openFile(page))
        return fail("Unable to open HTML fixture");
    view = editor.currentText();
    view->moveCursor(QTextCursor::End);
    editor.completeWord();
    completion = view->findChild<QCompleter *>();
    if (!completion || !completion->currentCompletion().startsWith("html  "))
        return fail("Missing HTML skeleton snippet");
    key(completion->popup(),Qt::Key_Tab,"\t");
    if (!view->toPlainText().startsWith("<!doctype html>\n<html lang=") ||
            view->textCursor().block().text() != "  " || view->textCursor().positionInBlock() != 2)
        return fail("HTML skeleton was not inserted or the caret is outside its body");
    if (editor.canChangePath(folder))
        return fail("Editor allowed a folder change while its open document was dirty");
    if (!editor.save() || !editor.canChangePath(folder) || !QDir().rename(folder,moved))
        return fail("Unable to rename the saved fixture folder");
    editor.pathRenamed(folder,moved);
    if (editor.currentText() != view || editor.currentPath() != moved + "/index.html")
        return fail("Renaming a folder lost or failed to retarget its open editor");
    if (!QFile::remove(editor.currentPath())) return fail("Unable to delete the fixture file");
    editor.pathRemoved(moved + "/index.html");
    if (editor.openPaths().contains(moved + "/index.html"))
        return fail("Deleted document was not closed");

    const auto types = dir.filePath("semantic.cpp");
    if (!writeFile(types,"auto x = object.siz;") || !editor.openFile(types))
        return fail("Unable to open semantic completion fixture");
    view = editor.currentText();
    cursor = view->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.movePosition(QTextCursor::PreviousCharacter);
    view->setTextCursor(cursor);
    editor.activateWindow();
    view->setFocus();
    QApplication::processEvents();
    using CompletionReply = std::function<void(QList<SemanticCompletion>)>;
    CompletionReply reply;
    editor.onCompletionRequested = [&](const LanguageSnapshot &snapshot, CompletionReply callback, bool explicitRequest) {
        if (snapshot.path == types && snapshot.line == 0 && snapshot.column == 19 && explicitRequest)
            reply = std::move(callback);
    };
    editor.completeWord();
    if (!reply) return fail("The editor did not request semantic completion at the cursor");
    reply({{"size", "member", "size()", 0, 16, 0, 19}});
    completion = view->findChild<QCompleter *>();
    if (!completion || !completion->currentCompletion().startsWith("size"))
        return fail("The semantic result did not reach the editor popup");
    key(completion->popup(),Qt::Key_Tab,"\t");
    if (view->toPlainText() != "auto x = object.size();")
        return fail("The semantic insertion did not honor its precise edit range");

    if (searchAndLineEditing(dir) != 0 || autosaveAndRecovery(dir) != 0) return 1;
    qInfo() << "PASS: safe file edits, search and replacement, line commands, suggestions, indentation, explorer renames, auto-save and recovery";
    return 0;
}
