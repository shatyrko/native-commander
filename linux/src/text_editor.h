#pragma once

#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

class Highlighter;
class MarkdownStyler;
class QKeyEvent;
class QPlainTextEdit;
class QTextCursor;
class QTextDocument;
class QTextEdit;

/// Where somebody changes a text file in the place where it is shown. Program texts keep their
/// colours. Markdown looks like the finished page, and only the line with the cursor shows its
/// signs. Reading and writing happen in the background; nothing is lost if one of them fails.
class TextEditor : public QWidget {
    Q_OBJECT

public:
    explicit TextEditor(QWidget *parent = nullptr);
    ~TextEditor() override;

    /// Where the person was in the text before.
    struct Place {
        int line = 0;     ///< Of the text.
        double share = 0; ///< Of the height of the page, if the line is not known.
    };
    /// Reads the file. The answer is `opened` or `notOpened`.
    void open(const QByteArray &path, const QString &language, bool isMarkdown, Place place);
    /// Forgets the file and everything that is not saved.
    void close();

    bool isOpen() const { return m_file != nullptr; }
    const QByteArray &path() const { return m_path; }
    /// Whether it is a page of Markdown, which can be shown as it is written.
    bool isPage() const { return m_isMarkdown; }
    int lines() const;
    Place place() const;
    bool isChanged() const;
    bool isSaving() const { return m_isBusy; }
    /// Whether anybody would miss something.
    bool isUnsaved() const { return isChanged() || m_isBusy; }

    /// `done` hears whether everything is on the disk now. What is wrong is told to the person.
    void save(std::function<void(bool)> done = {});
    /// Somebody else may have changed the file. As long as nothing is unsaved, the text follows it.
    void lookAgain();

    void setSourceShown(bool source);
    void setZoom(int zoom);
    void takeKeys();
    QString text() const;

signals:
    void opened();
    void notOpened(const QString &problem);
    /// Something is unsaved now, or nothing is any more.
    void stateChanged();
    void closeWanted();
    void zoomWanted(int by);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct File;
    struct Read;

    /// `isAgain`: the same file, whose text is only taken if nothing is wrong with it.
    void read(Place place, bool isAgain = false);
    void take(const Read &read, Place place);
    void write(const QString &text, bool anyway);
    void askWhatToDo(const QString &title, const QString &problem, bool canRead);
    void finish(bool saved);
    void applyLooks();
    void styleAll();

    QTextDocument *document() const;
    QTextCursor cursor() const;
    void setCursor(const QTextCursor &cursor);
    QWidget *field() const;

    bool isOwnKey(const QKeyEvent *event) const;
    bool handleKey(QKeyEvent *event);
    void beginLine();
    void indent(bool more);
    void surround(const QString &sign);

    QByteArray m_path;
    QString m_language;
    bool m_isMarkdown = false;
    bool m_asSource = false;
    int m_zoom = 0;
    QString m_step = QStringLiteral("    "); ///< What one step to the right is in this text.

    std::shared_ptr<File> m_file;
    bool m_isBusy = false;
    int m_request = 0;
    int m_savedRevision = 0;
    QList<std::function<void(bool)>> m_waiting;

    QPlainTextEdit *m_code;
    Highlighter *m_highlighter;
    QTextEdit *m_page;
    MarkdownStyler *m_styler;
    Highlighter *m_sourceHighlighter;
};
