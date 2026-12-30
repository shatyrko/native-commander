#pragma once

#include "preview.h"
#include "text_editor.h"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

class FolderView;
class FontView;
class Highlighter;
class Label;
class MediaView;
class ModelView;
class PackageView;
class PictureView;
class QKeyEvent;
class QPdfDocument;
class QPdfView;
class QPlainTextEdit;
class QTextBrowser;
class SheetView;

/// Shows what is in one file: a picture, a text, a finished page of Markdown, a PDF, what fills a
/// folder, or a few words about it. It has no buttons, and takes the keys only while somebody
/// changes a text. Files are read in the background.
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
    /// Whether films and music begin at once. Otherwise they wait for somebody who wants it.
    void setPlaysAtOnce(bool plays) { m_playsAtOnce = plays; }
    /// Only if a film or music is shown.
    MediaView *mediaView() const;

    /// What is shown now; it may still be the file before.
    const Preview *shown() const { return m_shown.get(); }
    /// Size, date, number of lines and so on, for people.
    QStringList facts() const;
    /// What cannot be known from the outside: the size of a picture, the number of pages.
    QStringList details() const;

    /// Markdown and web pages can be shown as a page or as they are written, and a text that was
    /// written without line breaks also with them.
    bool hasSource() const;
    bool isTidied() const;
    bool isSourceShown() const { return m_asSource; }
    void setSourceShown(bool source);

    /// Whether what is shown is a whole text that lies on a disk.
    bool canEdit() const;
    /// Opens the editor in place of the text, as soon as the text is there.
    void edit();
    /// Shows the file again as it is on the disk. What is not saved is lost.
    void endEditing();
    bool isEditing() const { return m_isEditing; }
    TextEditor *editor() const { return m_editor; }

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
    /// The editor has come or is about to go, so somebody else may need the keys.
    void editingChanged();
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
    void presentMedia(const Loaded &preview);
    template<typename View> View *made(View *&view);
    void showOnly(QWidget *widget);
    void beginEditing();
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
    SheetView *m_sheets;
    FolderView *m_folder;
    Label *m_message;
    QPdfDocument *m_document = nullptr;
    QPdfView *m_pages = nullptr;
    /// Those that few people need are made for the first file.
    PackageView *m_package = nullptr;
    ModelView *m_model = nullptr;
    FontView *m_font = nullptr;
    MediaView *m_media = nullptr;
    QList<QWidget *> m_views;
    QWidget *m_content = nullptr;   ///< The one of these that is shown.
    TextEditor *m_editor = nullptr; ///< Made when somebody needs it.
    bool m_isEditing = false;
    bool m_isEditWanted = false;
    /// Where the person was in the text that was changed just now.
    std::optional<TextEditor::Place> m_placeAfter;
    bool m_playsAtOnce = false;
    bool m_asSource = false;
    int m_textZoom = 0;
};
