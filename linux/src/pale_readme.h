#pragma once

#include "preview.h"

#include <QPixmap>

class QPainter;

/// The README of a small folder, in pale ink below its files.
class PaleReadme {
public:
    void set(const Readme &readme);
    const Readme &readme() const { return m_readme; }
    /// Colours or sizes have changed.
    void forgetPicture() { m_picture = {}; }
    /// Draws the beginning of it, or nothing if the room is too small to read something there.
    void draw(QPainter &painter, const QRect &room);
    static bool isRoomEnough(const QRect &room);

private:
    void render(const QSize &size, double ratio);

    Readme m_readme;
    QPixmap m_picture;
    QSize m_size;
};
