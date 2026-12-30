#pragma once

#include <QByteArray>
#include <QList>
#include <QMimeData>

class FilesOutside;
class QWidget;

/// Where dragged files come from.
enum class DragFrom {
    Folder,
    Shelf, ///< Files from anywhere, so they are copied if nobody says otherwise.
};

/// What other widgets and programs get to know about dragged files.
QMimeData *draggedFiles(const QList<QByteArray> &paths, DragFrom from);
/// Drags files out of a widget, until they are dropped.
void dragFiles(QWidget *widget, const QList<QByteArray> &paths, DragFrom from);
/// The same for files of which some are in an archive. Owns `outside`.
void dragFiles(QWidget *widget, const QList<QByteArray> &paths, FilesOutside *outside);
/// Whether they come from the Drop Zone.
bool isFromShelf(const QMimeData *data);
