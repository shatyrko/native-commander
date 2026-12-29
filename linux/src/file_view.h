#pragma once

#include "preview.h"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

class FolderView;
class Highlighter;
class Label;
class PictureView;
class QKeyEvent;
class QPdfDocument;
class QPdfView;
class QPlainTextEdit;
class QTextBrowser;

/// Shows what is in one file: a picture, a text, a finished page of Markdown, a PDF, what fills a
/// folder, or a few words about it. It has no buttons and never takes the keys. Files are read in
/// the background.
class FileView : public QWidget {
    Q_OBJECT

public:
    explicit FileView(QWidget *parent = nullptr);
    ~FileView() override;

    /// Reads a file, or takes it from those that were read lately. An older question is forgotten.
    void showFile(const QByteArray &path);
    /// Shows nothing but these words.
    void showNothing(const QString &text = {});
    /// Reads a file that will probably be wanted next.
    void readAhead(const QByteArray &path);

    /// Whether folders that come over a network are counted too.
    void setCountsFarFolders(bool counts);
    FolderView *folderView() const { return m_folder; }

    /// What is shown now; it may still be the file before.
    const Preview *shown() const { return m_shown.get(); }
    /// Size, date, number of lines and so on, for people.
    QStringList facts() const;
    /// What cannot be known from the outside: the size of a picture, the number of pages.
    QStringList details() const;

    /// Markdown can be shown as a page or as it is written.
    bool hasSource() const;
    bool isSourceShown() const { return m_asSource; }
    void setSourceShown(bool source);

    bool canZoom() const;
    /// 1 larger, -1 smaller, 0 the usual size.
    void zoom(int by);
    /// Scrolling, zooming, copying: true if the key meant something here.
    bool handleKey(QKeyEvent *event);
    /// The size that suits the file, if there is so much room.
    QSize wantedSize(const QSize &room) const;

signals:
    /// Something else is shown.
    void changed();
    /// It is the same file, but for example the zoom is different.
    void factsChanged();
    /// Somebody wants to go to something inside of the folder.
    void pathWanted(const QByteArray &path);

private:
    using Loaded = std::shared_ptr<const Preview>;

    void read(const QByteArray &path, bool whole, std::function<void(Loaded)> done);
    void readNow();
    void stopReading();
    void checkAgain(const Loaded &kept);
    void present(const Loaded &preview);
    void presentText();
    void presentPdf();
    void showOnly(QWidget *widget);
    void applyLooks();

    int m_request = 0;
    /// What is read now goes on as long as this is true.
    Archives::GoOn m_goOn;
    QTimer m_slow;
    QByteArray m_path;
    Loaded m_shown;
    /// What was read lately and what probably comes next.
    QList<Loaded> m_kept;

    PictureView *m_picture;
    QPlainTextEdit *m_text;
    Highlighter *m_highlighter;
    QTextBrowser *m_page;
    FolderView *m_folder;
    Label *m_message;
    QPdfDocument *m_document = nullptr;
    QPdfView *m_pages = nullptr;
    QWidget *m_content = nullptr; ///< The one of these that is shown.
    bool m_asSource = false;
    int m_textZoom = 0;
};
