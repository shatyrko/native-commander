#pragma once

#include <QAbstractScrollArea>
#include <QStringList>

#include <optional>

/// One table of a document.
struct Sheet {
    QString name;            ///< Empty if the document has only this one.
    QList<QStringList> rows; ///< The first one says what is in the columns.
    bool isCut = false;      ///< There are more rows.
};

/// The tables that the core has written as Markdown.
QList<Sheet> sheetsIn(const QString &markdown);

/// Tables like in a spreadsheet: the first row stays in its place, every column is as wide as it
/// needs, and there are tabs for several sheets. Cells can be selected and copied.
class SheetView : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit SheetView(QWidget *parent = nullptr);

    void setSheets(const QList<Sheet> &sheets);
    void setZoom(int zoom);
    int current() const { return m_current; }
    void setCurrent(int sheet);
    /// The size at which nothing has to be scrolled.
    QSize contentSize() const;

    /// The selected cells, or the whole sheet if none are.
    QString chosenText() const;
    void copy() const;
    void selectAll();
    /// Scrolling and changing the sheet.
    bool handleKey(QKeyEvent *event);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct Cell {
        int row = -1;
        int column = -1;
    };

    const Sheet &sheet() const { return m_sheets.at(m_current); }
    int rowHeight() const;
    int tabsHeight() const;
    /// The place for the numbers of the rows.
    int numbersWidth() const;
    void measure();
    void updateScrollBars();
    Cell cellAt(const QPoint &position) const;
    QRect chosen() const;
    /// Where the tabs are, from the left.
    QList<QRect> tabs() const;
    void scrollTo(const QPoint &position);

    QList<Sheet> m_sheets;
    int m_current = 0;
    int m_zoom = 0;
    /// The left ends of the columns, and the right end of the last one.
    QList<int> m_lefts;
    QList<bool> m_isNumber; ///< Columns that are aligned to the right.
    Cell m_from;
    Cell m_to;
};
