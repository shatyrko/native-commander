#pragma once

#include "controls.h"
#include "search.h"

/// The fields of a search, between the path of a pane and its list. What narrows the search down
/// stands below them as chips, and a click on a chip takes it away.
class SearchBar : public QWidget {
    Q_OBJECT

public:
    explicit SearchBar(QWidget *parent = nullptr);

    const SearchQuery &query() const { return m_query; }
    void setQuery(const SearchQuery &query);
    /// Puts the keys into the field for the name or the one for the contents.
    void takeKeys(bool contents);
    bool hasKeys() const { return m_name->hasFocus() || m_contents->hasFocus(); }
    /// What is wrong with the query, or nothing.
    void setProblem(const QString &text);

    /// Depends on the width, because the chips take as many lines as they need.
    int heightFor(int width) const;

    TextField *nameField() const { return m_name; }
    TextField *contentsField() const { return m_contents; }

signals:
    /// `typing` while a person is in the middle of a word.
    void queryChanged(bool typing);
    void folderWanted(const QByteArray &folder);
    void listWanted();
    void closeWanted();
    void activated();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Chip {
        QString text;
        std::function<void(SearchQuery &)> remove;
        QRect where;
    };

    void change(const std::function<void(SearchQuery &)> &change);
    void updateChips();
    /// Gives every chip its place in this width and returns the height of all lines.
    int placeChips(int width, QList<Chip> &chips) const;
    int chipAt(const QPoint &position) const;
    void showFilters();
    void place();

    SearchQuery m_query;
    TextField *m_name;
    TextField *m_contents;
    IconButton *m_filters;
    IconButton *m_close;
    QList<Chip> m_chips;
    QString m_problem;
    int m_hovered = -1;
    bool m_filling = false;
};
