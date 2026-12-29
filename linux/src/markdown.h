#pragma once

#include <QByteArray>
#include <QTextDocument>

struct Readme;

/// Air between the lines, coloured headings, plates behind code. `zoom` is added to the sizes.
void styleMarkdown(QTextDocument *document, int zoom);

/// A picture that a page beside it names. Nothing comes from the network, and a page without a
/// folder shows none.
QVariant pictureForPage(const QByteArray &folder, const QUrl &name, int widest);

/// A finished page that somebody draws, with the pictures beside its file.
class PageDocument : public QTextDocument {
public:
    using QTextDocument::QTextDocument;
    /// Without a folder, pictures are left out.
    QByteArray folder;
    /// Sets its text and its looks. Long lines are broken, because nobody can scroll it to the
    /// side.
    void setReadme(const Readme &readme, int size, int zoom);

protected:
    QVariant loadResource(int type, const QUrl &name) override;
};
