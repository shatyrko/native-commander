#pragma once

#include "apps.h"

/// A program that files can be sent with, and how it wants to get them.
struct Receiver {
    enum class Way {
        Send,      ///< It takes files and asks to whom (Telegram).
        Mail,      ///< A new message with the files.
        Open,      ///< It opens files, and that is sending (LocalSend, KDE Connect).
        Clipboard, ///< It takes them only when somebody pastes them.
    };
    App app;
    Way way = Way::Clipboard;

    /// A folder has to become an archive first.
    bool needsFiles() const { return way != Way::Open; }
};

/// The installed ones; those in `order`, by their ids, come first. Slow: asks the disk.
QList<Receiver> receivers(const QStringList &order);

/// Gives the files to the program. False if it did not start.
bool send(const Receiver &receiver, const QList<QByteArray> &files, QString &problem);
