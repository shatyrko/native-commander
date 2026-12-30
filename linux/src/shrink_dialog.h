#pragma once

#include "dialog.h"
#include "pdf_files.h"
#include "store.h"

#include <QImage>

#include <array>

/// The same piece of a page twice: as it is, and as it will be.
class BeforeAfter : public QWidget {
    Q_OBJECT

public:
    explicit BeforeAfter(QWidget *parent = nullptr);
    /// Without pictures the text says why.
    void set(const QImage &before, const QImage &after, const QString &text);
    /// How large each picture has to be, in pixels of the screen.
    QSize pixels() const;
    bool hasPictures() const { return !m_before.isNull() && !m_after.isNull(); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QSize piece() const;

    QImage m_before;
    QImage m_after;
    QString m_text;
};

/// Asks how small PDF files should be. Every answer is tried with the first file, so its real size
/// and its real looks are visible before anything happens.
class ShrinkDialog : public Dialog {
    Q_OBJECT

public:
    static constexpr int levels = 3;
    static PdfFineness finenessOf(int level);

    struct Order {
        PdfFineness fineness;
        QByteArray folder;
        QStringList stems; ///< The names of the new files without ".pdf".
        QByteArray ready;  ///< The new first file, if it is made already.
    };

    /// `here` is the folder of the files, `there` that of the other pane; empty if there is none.
    ShrinkDialog(QWidget *window, Settings &settings, PdfFiles files, const QStringList &problems,
                 const QByteArray &here, const QByteArray &there);
    ~ShrinkDialog() override;

    void openHere();
    Choice *level() const { return m_level; }
    TextField *name() const { return m_name; }
    Label *summary() const { return m_summary; }
    BeforeAfter *view() const { return m_view; }

signals:
    void chosen(const PdfFiles &files, const ShrinkDialog::Order &order);

private:
    struct Tried {
        bool isDone = false;
        qint64 size = 0;
        int pictures = 0;
        QByteArray bytes; ///< Empty if it is too long to be kept.
        QImage before;
        QImage after;
        QString problem;
    };

    void tryNext();
    void updateAll();
    void go();

    Settings &m_settings;
    PdfFiles m_files;
    QByteArray m_here;
    QByteArray m_there;
    qint64 m_size;
    std::array<Tried, levels> m_tried;
    Archives::GoOn m_goOn;
    Choice *m_level;
    Label *m_about;
    BeforeAfter *m_view;
    Label *m_summary;
    TextField *m_name = nullptr;
    Choice *m_where = nullptr;
    Button *m_go;
};
