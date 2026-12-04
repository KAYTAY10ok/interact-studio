#pragma once

#include <QFontDatabase>
#include <QFontInfo>

inline QFont defaultEditorFont() {
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#if defined(Q_OS_MACOS)
    const QStringList preferred{"Menlo", "Monaco", "Courier New"};
#elif defined(Q_OS_WIN)
    const QStringList preferred{"Consolas", "Courier New"};
#else
    const QStringList preferred{"Droid Sans Mono"};
#endif
    const auto available = QFontDatabase().families();
    for (const auto &family : preferred) {
        if (!available.contains(family, Qt::CaseInsensitive)) continue;
        font.setFamily(family);
        break;
    }
    font.setStyleHint(QFont::Monospace);
    if (!QFontInfo(font).fixedPitch()) font.setFamily(QStringLiteral("monospace"));
    font.setPointSize(11);
    return font;
}
