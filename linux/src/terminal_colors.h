#pragma once

#include <native_commander_terminal.h>

#include <QColor>
#include <QString>

/// The sixteen colours for programs in a terminal, and its ground and text, for the theme of now.
NcPalette terminalPalette();
/// The same for any theme. All of them can be read on their ground.
NcPalette terminalPalette(const QString &theme, bool dark);

/// How well one colour can be read on another one, from 1 to 21, as the rules for web pages define
/// it.
double contrast(QRgb one, QRgb other);
