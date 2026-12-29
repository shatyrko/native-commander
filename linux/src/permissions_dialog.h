#pragma once

#include "dialog.h"
#include "operations.h"

/// Who may do what: a line for the owner, the group and the others, with a box for each permission.
/// A box can also say that the files are not alike.
class PermissionGrid : public QWidget {
    Q_OBJECT

public:
    static constexpr int rows = 3;
    static constexpr int columns = 4;

    /// `all` are the bits that all files have, `any` those that at least one of them has.
    PermissionGrid(uint all, uint any, QWidget *parent = nullptr);

    void setNames(const QString &owner, const QString &group);
    /// What the third column is called, which means something else for a folder.
    void setThird(const QString &title);
    /// All boxes at once.
    void setMode(uint mode);

    uint on() const { return m_on; }
    uint mixed() const { return m_mixed; }
    static uint bitOf(int row, int column);
    /// The box under the pointer, otherwise the one that has the keys.
    uint current() const;
    QRect box(int row, int column) const;

    QSize sizeHint() const override;

signals:
    void toggled();
    /// Another box is the current one.
    void moved();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    /// The box at a point, as one number; -1 if there is none.
    int boxAt(const QPoint &point) const;
    void toggle(int index);
    void setHovered(int index);

    uint m_on;
    uint m_mixed;
    uint m_wasMixed;
    QString m_names[2];
    QString m_third;
    int m_at = 0;
    int m_hovered = -1;
};

/// Changes who may do what with some files and folders. Only what the person changes here is
/// changed.
class PermissionsDialog : public Dialog {
    Q_OBJECT

public:
    struct About {
        QList<QByteArray> paths;
        Operations::Modes modes;
        /// Only of a single file.
        QString owner;
        QString group;
        QByteArray link; ///< The person chose this link, which leads to the file.
    };

    PermissionsDialog(QWidget *window, Operations &operations, About about);

    void openHere() { open(m_grid); }
    PermissionGrid *grid() const { return m_grid; }
    /// What would be done now.
    Operations::ModeChange change() const;

private:
    void numberTyped(const QString &text);
    void updateAll();
    void explain();
    void go();

    Operations &m_operations;
    About m_about;
    bool m_isExact = false; ///< The person typed a number, so everything is meant.
    bool m_isHalfTyped = false;

    PermissionGrid *m_grid;
    Label *m_meaning;
    TextField *m_number;
    Label *m_letters;
    Switch *m_inside;
    Label *m_result;
    Label *m_problem;
    Button *m_go;
};

/// Reads the permissions on a background thread and opens the window then.
void askForPermissions(QWidget *window, Operations &operations, const QList<QByteArray> &paths);
