#pragma once

#include "icons.h"

#include <QString>

class QPainter;
class QRect;

/// A line for something inside of a folder or an archive, with a bar that says how much of the
/// whole it is.
struct ShareRow {
    Icon icon = Icon::None;
    QString text;
    QString value;
    double share = -1; ///< From 0 to 1; without a bar if it is less than 0.
    bool isQuiet = false;
};

void drawShareRow(QPainter &painter, const QRect &where, const ShareRow &row);
