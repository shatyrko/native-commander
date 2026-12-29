#pragma once

#include <QSyntaxHighlighter>

struct Language;

/// The colours for program texts and headings; they fit every theme of their brightness.
struct CodeColors {
    QColor keyword, string, number, comment, name;
};
CodeColors codeColors(bool dark);

/// Colours a program text: comments, strings, numbers, words of the language and names of
/// functions. It knows no grammar, which is enough to read a file quickly.
class Highlighter : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit Highlighter(QTextDocument *document);

    void setLanguage(const QString &language);

    /// By the name of the file, or by its first line; empty for a text that is not a program.
    static QString languageOf(const QString &fileName, const QString &beginning);

protected:
    void highlightBlock(const QString &text) override;

private:
    void highlightMarkup(const QString &text);
    void highlightMarkdown(const QString &text);
    void highlightDiff(const QString &text);

    const Language *m_language = nullptr;
    QString m_name;
};
