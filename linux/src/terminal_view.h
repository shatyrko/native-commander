#pragma once

#include <native_commander_terminal.h>

#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QHash>
#include <QPainter>
#include <QRawFont>
#include <QSocketNotifier>
#include <QTimer>

#include <functional>
#include <memory>

/// How terminals look and what they start.
struct TerminalChoice {
    QString shell; ///< Empty for the one of the person.
    QString font;  ///< A family; empty for the one of the system.
    int fontSize = 13;
    int history = 10'000;
};

/// One shell and its screen. The core knows what the programs mean; this draws it and passes on
/// what a person does.
class TerminalView : public QAbstractScrollArea {
    Q_OBJECT

public:
    struct State {
        QString title;   ///< What the program calls itself.
        QString program; ///< What runs.
        QByteArray folder;
        bool busy = false; ///< Something else than the shell runs.
        bool ended = false;
        int exitCode = 0;
    };

    TerminalView(const QByteArray &folder, const TerminalChoice &choice, QWidget *parent = nullptr);
    ~TerminalView() override;

    /// Why there is no shell; empty if there is one.
    const QString &problem() const { return m_problem; }
    void setChoice(const TerminalChoice &choice);
    /// Asks the system, so not for every picture.
    State state() const;

    /// Which commands of the window work although this has the keys.
    void setCommandKeys(std::function<bool(const QKeySequence &)> isCommand) {
        m_isCommand = std::move(isCommand);
    }

    bool insertPaths(const QList<QByteArray> &paths);
    NcWent goTo(const QByteArray &folder);
    bool hasSelection() const;
    void copy();
    void paste();
    void selectAll();
    /// The next place with this text; false if it is nowhere. An empty text ends the search.
    bool find(const QString &text, bool upwards);

    /// What can be seen, line by line.
    QString text() const;
    QSizeF cellSize() const { return {m_cellWidth, m_cellHeight}; }
    int columns() const { return static_cast<int>(m_screen.columns); }
    int rows() const { return static_cast<int>(m_screen.rows); }

signals:
    /// Something new is on the screen.
    void changed();
    void keysTaken(bool taken);
    void menuWanted(const QPoint &globalPosition);
    void findWanted();
    void newTabWanted();
    void closeWanted();
    void tabWanted(int step);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    bool focusNextPrevChild(bool) override { return false; }
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    struct Free {
        void operator()(NcTerminal *terminal) const { nc_terminal_free(terminal); }
    };
    struct Spot {
        quint32 column;
        quint32 row;
        bool rightHalf;
    };
    /// A face of the font, with the glyphs that were looked up in it already.
    struct Face {
        QFont font;
        QRawFont raw;
        QHash<quint32, quint32> glyphs;
    };

    void measure();
    void resizeTerminal();
    void refresh();
    void looksChanged();
    /// Whether this key does something here and not in the program.
    bool isOwnKey(const QKeyEvent *event) const;
    bool runOwnKey(const QKeyEvent *event);
    bool isForWindow(const QKeyEvent *event) const;
    void pasteFrom(int mode);
    Spot spotAt(const QPointF &position) const;
    bool tellMouse(NcMouseAct act, Qt::MouseButton button, const QMouseEvent *event);
    void dragSelection();

    QRectF cellRect(int column, int row, int cells = 1) const;
    void updateRow(int row);
    void paintRow(QPainter &painter, int row);
    void paintGlyphs(QPainter &painter, int row);
    void paintAlone(QPainter &painter, int column, int row, const NcCell &cell);
    void paintShape(QPainter &painter, const QRectF &where, const NcShape &shape, QRgb color,
                    QRgb ground) const;
    void paintLines(QPainter &painter, const QRectF &where, const NcCell &cell) const;
    void paintCursor(QPainter &painter);
    double aligned(double length) const;
    QRgb groundOf(const NcCell &cell) const;

    std::unique_ptr<NcTerminal, Free> m_terminal;
    std::unique_ptr<QSocketNotifier> m_signal;
    QString m_problem;
    TerminalChoice m_choice;
    std::function<bool(const QKeySequence &)> m_isCommand;

    /// The last screen. Its cells are a copy, to see what changes.
    NcScreen m_screen{};
    QList<NcCell> m_cells;
    Face m_faces[4]; ///< Usual, bold, italic, both.
    double m_cellWidth = 8;
    double m_cellHeight = 16;
    double m_baseline = 12;
    double m_line = 1; ///< How thick thin lines are.
    double m_ratio = 1;

    QTimer m_pause;  ///< Between two pictures, so that much output does not cost much.
    QTimer m_resize; ///< While somebody drags an edge.
    QTimer m_drag;   ///< Selects further while the pointer is outside.
    QPointF m_pointer;
    QElapsedTimer m_lastClick;
    int m_clicks = 0;
    bool m_selecting = false;
    bool m_told = false; ///< The program got the press, so it gets the release.
    Qt::MouseButton m_toldButton = Qt::NoButton;
    double m_wheel = 0;
    QString m_preedit;
    bool m_filling = false;
};
