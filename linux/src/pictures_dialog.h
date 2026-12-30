#pragma once

#include "dialog.h"
#include "picture_files.h"
#include "store.h"

#include <QAbstractScrollArea>
#include <QSet>
#include <QTimer>

class QBoxLayout;

/// What files are now, and what they will be.
class ChangeList : public QAbstractScrollArea {
    Q_OBJECT

public:
    struct Line {
        QString before;
        QString after; ///< Empty if nothing happens with it.
        QString note;
    };

    explicit ChangeList(QWidget *parent = nullptr);
    void setLines(QList<Line> lines);
    const QList<Line> &lines() const { return m_lines; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QList<Line> m_lines;
};

/// Asks into which format pictures are converted. The names of the new files are visible before
/// anything happens, and so is the size of the first one.
class PicturesDialog : public Dialog {
    Q_OBJECT

public:
    /// `here` is the folder of the files, `there` that of the other pane; empty if there is none.
    PicturesDialog(QWidget *window, Settings &settings, QList<QByteArray> files,
                   const QByteArray &here, const QByteArray &there);

    void openHere();

signals:
    /// `files` are those that are converted.
    void chosen(const QList<QByteArray> &files, const PictureFiles::Order &order,
                const QByteArray &folder);

private:
    PictureFiles::Order order() const;
    QByteArray folder() const;
    void updateAll();
    void look();
    void plan();
    void tryFirst();
    void go();

    Settings &m_settings;
    QList<QByteArray> m_files;
    QList<QByteArray> m_chosen;
    QByteArray m_here;
    QByteArray m_there;
    QList<PictureFiles::Format> m_formats;
    Choice *m_format;
    QWidget *m_qualities;
    Choice *m_quality;
    Choice *m_size;
    Choice *m_where = nullptr;
    Choice *m_taken;
    ChangeList *m_list;
    Label *m_example;
    Button *m_go;

    /// The names in the folder for the new files.
    QSet<QString> m_names;
    QTimer m_later;
    QImage m_first;
    bool m_isTrying = false;
    PictureFiles::Order m_tried;
};
