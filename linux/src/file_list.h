#pragma once

#include "format.h"
#include "icons.h"
#include "listing.h"
#include "pale_readme.h"
#include "thumbnails.h"

#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <array>
#include <functional>

/// How much of its colour a pane takes: little, so that names stay readable in every theme.
constexpr double tintShare = 0.13;

class FilesOutside;
class QLabel;
class QLineEdit;

/// The columns behind the name, from left to right.
enum class Column { Name, Kind, Size, Modified };
constexpr int columnCount = 4;

struct ColumnSetup {
    std::array<bool, columnCount> shown{true, false, true, true};
    /// In lengths of the design. The name takes what is left.
    std::array<int, columnCount> width{0, 90, 92, 150};
};

/// Files that a running job is going to create here, drawn pale until they are there.
struct ExpectedFile {
    QByteArray name;
    bool folder = false;
    double done = 0; ///< From 0 to 1.
};

class FileHeader;

/// How large the pictures of the grid can be, in lengths of the design.
constexpr int leastTile = 72;
constexpr int usualTile = 128;
constexpr int mostTile = 560;

/// The list of files. It draws the rows itself and asks the core only for those that can be seen,
/// so its speed does not depend on the size of the folder.
///
/// The row above the first entry is ".." if there is a folder above. Inside of this class a line is
/// what is on the screen, with "..", and a row is a row of the listing.
///
/// As a grid it shows the same lines as tiles, one after the other from left to right. Marks, keys,
/// dragging and the rest work in the same way there; see file_grid.cpp.
class FileList : public QAbstractScrollArea {
    Q_OBJECT
    Q_MOC_INCLUDE("files_outside.h")

public:
    /// What the rows are: a folder, what a search has found by name, or by contents, with the line.
    enum class Rows { Folder, Found, FoundLines };
    /// In the columns this is one of several lists side by side, with nothing but names; see
    /// Columns.
    enum class View { List, Grid, Columns };

    explicit FileList(QWidget *parent = nullptr);

    /// Before `setListing` when the rows are of another sort. `wanted` is painted in the lines.
    void setRows(Rows rows, const QRegularExpression &wanted = {});
    Rows rows() const { return m_rows; }

    /// Shows another folder. The cursor goes to the entry with this path, or to "..".
    void setListing(std::shared_ptr<Listing> listing, const QByteArray &folder,
                    const QByteArray &cursor = {});
    /// Shows the same folder as it is now. The cursor, the marks and the place stay.
    void refresh(std::shared_ptr<Listing> listing);
    /// The sizes of folders in the listing have changed. Those of these folders still grow.
    void sizesChanged(const QSet<QByteArray> &growing);
    /// Stands below the files if there is room.
    void setReadme(const Readme &readme);
    const Readme &readme() const { return m_readme.readme(); }
    /// The place below the files.
    QRect roomBelow() const;
    /// After folders were opened, closed or read again inside of the listing.
    void contentsChanged(const QByteArray &cursor);
    /// Shows a text instead of files: while reading, or why the folder cannot be shown.
    void setMessage(const QString &text);
    const QString &message() const { return m_message; }

    Listing *listing() const { return m_listing.get(); }
    const std::shared_ptr<Listing> &sharedListing() const { return m_listing; }
    const QByteArray &folder() const { return m_folder; }

    /// The entry under the cursor; nothing on "..".
    std::optional<uint32_t> cursor() const { return m_cursor; }
    QByteArray cursorPath() const;
    void setCursor(std::optional<uint32_t> id);
    void setCursorPath(const QByteArray &path);
    /// To the next entry (1) or the one before (-1), never to ".."; false at the ends.
    bool moveCursor(int by);
    /// The path of the entry beside the cursor; empty at the ends.
    QByteArray pathBeside(int by) const;
    /// Scrolls until the cursor can be seen.
    void showCursor() { ensureVisible(lineOf(m_cursor)); }
    /// The path of the entry at this point of the viewport, inside of the folder.
    QByteArray pathAt(const QPoint &position) const;
    /// Where the icon under the cursor is in the viewport; not valid if it cannot be seen.
    QRect cursorIconRect() const;

    /// The full paths of what an operation is about: the marks, or the entry under the cursor.
    QList<QByteArray> chosenPaths() const;

    void sortBy(Column column, Qt::SortOrder order);
    Column sortColumn() const { return m_sortColumn; }
    Qt::SortOrder sortOrder() const { return m_sortOrder; }
    void setFilter(const QString &text);
    const QString &filter() const { return m_filter; }
    void setHiddenShown(bool shown);
    bool isHiddenShown() const { return m_hiddenShown; }
    void setColumns(const ColumnSetup &columns);
    const ColumnSetup &columns() const { return m_columns; }
    void setStriped(bool striped);
    bool isStriped() const { return m_striped; }
    void setView(View view);
    View view() const { return m_view; }
    /// The side of the pictures of the grid. The first tile on the screen stays there.
    void setTileSide(int side);
    int tileSide() const { return m_tile; }
    /// Whether the list shows small pictures in place of the icons. The grid always does.
    void setPictures(bool pictures);
    bool arePicturesShown() const { return m_pictures; }
    /// See Pane::setTint.
    void setTint(const QColor &tint);
    const QColor &tint() const { return m_tint; }
    /// The colour behind the names.
    QColor ground() const;

    /// Every change of the marks goes through here, so that the pane can count them.
    void changeMarks(const std::function<void(Listing &)> &change);
    void markCursorAndGoOn();

    /// Whether this is the pane that gets the keys.
    void setActive(bool active);
    bool isActive() const { return m_active; }

    /// While this is not zero, nobody may replace the rows: a menu is open or files are dragged.
    bool isHeldStill() const { return m_held > 0 || m_rename; }
    void holdStill(bool hold);

    /// Those that have a row by now are drawn there.
    void setExpected(const QList<ExpectedFile> &files);
    /// Files on their way that have no row of their own in the folder yet.
    qsizetype expectedCount() const { return m_expected.size(); }
    /// Files that were cut, by full path: drawn pale until they are pasted.
    void setCut(const QSet<QByteArray> &paths);

    /// Changes the name in its row. Doing it again selects the next part of the name.
    void startRename();
    /// Whether something of `chosenPaths` lies in an archive, where nothing can be changed.
    bool isChoicePacked() const;
    bool isRenaming() const { return m_rename != nullptr; }

    int lineCount() const;
    int linesOnScreen() const;
    int scrollPosition() const;
    void setScrollPosition(int position);

    double lastSortMilliseconds() const { return m_sortMilliseconds; }
    double lastFilterMilliseconds() const { return m_filterMilliseconds; }

signals:
    void painted();
    void activated(uint32_t id);
    void parentWanted();
    /// The arrow in front of a folder, or the key Right.
    void folderOpenWanted(uint32_t id);
    void cursorChanged();
    void marksChanged();
    void expectedChanged();
    void sortChanged();
    void menuWanted(const QPoint &globalPosition, bool onEntry);
    void headerMenuWanted(const QPoint &globalPosition);
    void columnsChanged();
    void tileSideChanged();
    void renameWanted(const QByteArray &path, const QString &newName);
    /// Files were dropped on this folder.
    void dropped(const QList<QByteArray> &paths, const QByteArray &folder, Qt::DropAction action);
    /// Files from an archive are dragged, perhaps to another program.
    void leavingArchive(FilesOutside *files);
    void focused();
    void escaped();  ///< Esc, and there was nothing here to give up.
    void released(); ///< The list may change again; see isHeldStill.

protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    bool focusNextPrevChild(bool) override { return false; }
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class FileHeader;

    struct Texts {
        QString name, kind, size, modified, place, line, lineRest;
        int nameWidth = 0;
        /// The part of the line that was looked for, in pixels.
        int wantedLeft = 0;
        int wantedWidth = 0;
        Icon icon = Icon::Document;
        bool pictured = false; ///< There may be a picture of its contents.
        QString nameRest;      ///< The second line of a name in the grid.
    };

    /// Where the columns are now; those that do not fit in a narrow pane are left out.
    struct Place {
        Column column;
        int left;
        int width;
    };

    bool hasParentLine() const {
        return m_rows == Rows::Folder && !isTop(m_folder) && !isColumns();
    }
    void addHit(Texts &texts, const NcRow &row, int width) const;
    int rowHeight() const;
    int listTop() const;
    int lineAt(const QPoint &position) const;
    QRect lineRect(int line) const;
    int lineOf(std::optional<uint32_t> id) const;
    std::optional<NcRow> rowAtLine(int line) const;
    std::optional<uint32_t> idAtLine(int line) const;
    QList<Place> places() const;
    /// Where a click marks: the icon, or the corner of a tile.
    QRect iconRect(int line, int depth) const;
    int nameLeft(int depth) const;

    void drawLine(QPainter &painter, int line, const QList<Place> &places);
    void drawExpected(QPainter &painter, int index, const QRect &rect, const QList<Place> &places);

    bool isGrid() const { return m_view == View::Grid; }
    bool isColumns() const { return m_view == View::Columns; }
    /// How many lines stand side by side.
    int across() const;
    int rowsFor(int lines) const { return (lines + across() - 1) / across(); }
    /// The part of the cell of a line that belongs to its tile.
    QRect tileRect(int line) const;
    QRect tilePicture(const QRect &tile) const;
    QRect tileName(const QRect &tile) const;
    void drawTile(QPainter &painter, int line);
    void drawExpectedTile(QPainter &painter, int index, const QRect &tile);
    void drawTileName(QPainter &painter, const QRect &tile, const QStringList &lines,
                      const QFont &font, const QColor &ink, const QColor &plate);
    void breakName(Texts &texts, const QString &name, const QFont &font) const;
    bool moveInGrid(int key, bool extend);
    void setTopLine(int line);
    Thumbnails::Wish wishFor(const NcRow &row) const;
    int pictureSide() const;
    bool drawPicture(QPainter &painter, const QRect &place, const NcRow &row, const Texts &texts);
    void wantPictures();

    void startBand(const QPoint &position, bool add);
    void updateBand();
    void drawBand(QPainter &painter);
    const Texts &textsOf(const NcRow &row);
    void forgetTexts();
    void updateFonts();
    void updateScrollBar();
    void setCursorLine(int line, bool extend = false);
    void ensureVisible(int line);
    void setHoverLine(int line, bool onIcon);
    void typed(const QString &text);
    void markToAnchor(int line);
    void startDrag();
    QByteArray dropFolderAt(const QPoint &position, int *line) const;
    bool canChange(const QByteArray &folder) const;
    Qt::DropAction dropActionFor(const QDropEvent *event, const QByteArray &target) const;
    void finishRename(bool accept, int go = 0, bool leaving = false);
    void placeRename();

    std::shared_ptr<Listing> m_listing;
    QByteArray m_folder;
    Rows m_rows = Rows::Folder;
    QRegularExpression m_wanted;
    QString m_message;
    std::optional<uint32_t> m_cursor;
    /// Where a range of marks started; lines of the last range, to take it back when it shrinks.
    int m_anchor = -1;
    int m_rangeEnd = -1;
    /// The line of the cursor before the folder was read again.
    int m_lineBefore = 0;

    Column m_sortColumn = Column::Name;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    QString m_filter;
    bool m_hiddenShown = false;
    /// Folders whose sizes are being counted.
    QSet<QByteArray> m_counted;
    PaleReadme m_readme;
    bool m_striped = true;
    View m_view = View::List;
    int m_tile = usualTile;
    bool m_pictures = true;
    /// The first line on the screen, which stays there when the number of tiles in a row changes.
    int m_topLine = 0;
    int m_acrossBefore = 1;
    bool m_placing = false;
    bool m_active = false;
    QColor m_tint;
    ColumnSetup m_columns;
    FileHeader *m_header;

    QHash<uint32_t, Texts> m_texts;
    int m_textsNameWidth = -1;
    QFont m_font;
    QFont m_folderFont;
    QFont m_smallFont;
    double m_sortMilliseconds = 0;
    double m_filterMilliseconds = 0;

    QString m_typed;
    QElapsedTimer m_typedAt;

    int m_hoverLine = -1;
    bool m_hoverIcon = false;
    QPoint m_pressedAt;
    int m_pressedLine = -1;
    bool m_clickClears = false;
    int m_held = 0;

    /// A frame that is drawn with the mouse; from where in the contents to where on the screen.
    bool m_banding = false;
    QPoint m_bandFrom;
    QPoint m_bandTo;
    QList<uint32_t> m_bandBase; ///< What was marked before and stays marked.

    bool m_dropping = false;
    int m_dropLine = -1;
    QTimer m_dropOpen;
    QTimer m_dropScroll;
    int m_dropScrollStep = 0;

    QList<ExpectedFile> m_expected;
    /// Entries that are there already and still grow, such as a folder that files are copied into.
    QHash<QByteArray, double> m_growing;
    QSet<QByteArray> m_cut;

    QLineEdit *m_rename = nullptr;
    QLabel *m_renameProblem = nullptr;
    QByteArray m_renamePath;
    bool m_renameEnding = false;
};
