#pragma once

#include <QKeyEvent>

/// The key as it is called on an English keyboard. A person who writes Ukrainian or Greek presses
/// the key with the S on it and means S. On X11 and Wayland the scan code says which key it was.
inline int latinKey(const QKeyEvent *event) {
    // The key above Tab has another character on it in every second country.
    const auto held = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    if (event->nativeScanCode() == 49 && held == Qt::ControlModifier)
        return Qt::Key_QuoteLeft;
    if (event->key() < 0x80 || event->key() >= Qt::Key_Escape)
        return event->key();
    static constexpr struct {
        quint32 first;
        const char *letters;
    } rows[] = {{24, "QWERTYUIOP"}, {38, "ASDFGHJKL"}, {52, "ZXCVBNM"}};
    for (const auto &row : rows)
        for (quint32 i = 0; row.letters[i] != 0; ++i)
            if (event->nativeScanCode() == row.first + i)
                return row.letters[i];
    return event->key();
}
