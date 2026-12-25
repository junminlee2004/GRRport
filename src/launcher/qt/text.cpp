// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <QFontMetrics>
#include <QStringList>

#include "core/language/language.h"
#include "launcher/qt/text.h"

namespace GrrPort::Launcher {

QString Tr(std::string_view english, const std::vector<std::string>& values) {
    return QString::fromStdString(Language::Text(english, values));
}

QFont DialogFont() {
    QFont font;
    font.setFamilies({QStringLiteral("Tahoma"), QStringLiteral("Noto Sans")});
    font.setPixelSize(11);
    // The dialogs' places are measured for Tahoma. A wider typeface in its place is drawn narrower.
    constexpr int TahomaWidth = 215;
    const int width = QFontMetrics{font}.horizontalAdvance(
        QStringLiteral("The quick brown fox jumps over the lazy dog"));
    if (width > TahomaWidth) {
        font.setStretch(100 * TahomaWidth / width);
    }
    return font;
}

} // namespace GrrPort::Launcher
