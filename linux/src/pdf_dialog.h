#pragma once

#include "dialog.h"
#include "pages_view.h"
#include "store.h"

#include <QSet>

/// Opens PDF files in the background and asks for the passwords that are needed. Deletes itself.
class PdfOpening : public QObject {
    Q_OBJECT

public:
    /// Which contents stay in the memory. The others come without them, see PdfFile::light().
    enum class Keeps { All, First };
    PdfOpening(QWidget *window, QList<QByteArray> files, Keeps keeps = Keeps::All);
    ~PdfOpening() override;

signals:
    /// `problems` tells about those that cannot be read. Nothing comes if the person gives up.
    void finished(const PdfFiles &files, const QStringList &problems);

private:
    void next();
    void take(const PdfFile::Opened &opened);
    void add(const std::shared_ptr<const PdfFile> &file);
    void ask();

    QWidget *m_window;
    QList<QByteArray> m_paths;
    Keeps m_keeps;
    qsizetype m_at = 0;
    PdfFiles m_files;
    QStringList m_problems;
    QTimer m_slow;
    QPointer<Dialog> m_waiting;
};

/// All pages of one or several PDF files. They can be moved, turned and left out, and become one
/// new file or many. Merging, splitting, taking pages out and removing a password are the same
/// thing here.
class PdfDialog : public Dialog {
    Q_OBJECT

public:
    enum class Parts { One, Each, Some };
    struct Order {
        QList<QList<PdfPage>> files;
        QByteArray folder;
        QStringList stems; ///< The names of the new files without ".pdf".
    };

    /// `here` is the folder of the files, `there` that of the other pane; empty if there is none.
    PdfDialog(QWidget *window, Settings &settings, PdfFiles files, const QStringList &problems,
              const QByteArray &here, const QByteArray &there);

    void openHere();
    PagesView *view() const { return m_view; }
    TextField *numbers() const { return m_numbers; }
    TextField *name() const { return m_name; }
    Choice *parts() const { return m_parts; }
    TextField *each() const { return m_each; }
    Label *summary() const { return m_summary; }

signals:
    void chosen(const PdfFiles &files, const PdfDialog::Order &order);

private:
    void updateAll();
    void look();
    QByteArray folder() const;
    int pagesEach() const;
    Order order() const;
    void go();

    Settings &m_settings;
    PdfFiles m_files;
    QByteArray m_here;
    QByteArray m_there;
    TextField *m_numbers;
    PagesView *m_view;
    Label *m_summary;
    Choice *m_parts;
    TextField *m_each;
    Label *m_eachText;
    TextField *m_name;
    Choice *m_where = nullptr;
    Label *m_problem;
    Button *m_go;
    /// The names in the folder for the new files.
    QSet<QString> m_names;
};
