#pragma once

#include <QTreeView>

/// The list of files. A tree view without a tree: unlike a table view it handles rows, not cells,
/// so the arrow keys, Home, End and typing the start of a name work as in every file manager.
class FileView : public QTreeView {
    Q_OBJECT

public:
    explicit FileView(QWidget *parent = nullptr);

signals:
    /// After the rows were drawn; for measuring.
    void painted();

protected:
    void paintEvent(QPaintEvent *event) override;
};
