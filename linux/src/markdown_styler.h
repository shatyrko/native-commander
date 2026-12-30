#pragma once

#include <QSyntaxHighlighter>
#include <QTextBlock>

/// What a character in a line of Markdown is. Several can be true at once.
enum MarkdownPart : quint16 {
    PartSign = 0x01, ///< Only for the machine: the ** around a word, the address of a link.
    PartBold = 0x02,
    PartItalic = 0x04,
    PartStruck = 0x08,
    PartCode = 0x10,
    PartLink = 0x20,
    PartPale = 0x40,   ///< A quotation, or something that is done.
    PartBullet = 0x80, ///< The sign before an item of a list, which stays visible.
    PartTable = 0x100,
};

/// One line of Markdown taken apart.
struct MarkdownLine {
    int heading = 0; ///< From 1 to 6; 0 for an ordinary line.
    bool isRule = false;
    QList<quint16> parts; ///< For each character.
};
MarkdownLine markdownLine(const QString &text);

/// Lets Markdown look like a finished page while somebody writes it. Nothing in the text changes:
/// the signs are only hidden, except in the line with the cursor.
class MarkdownStyler : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit MarkdownStyler(QObject *parent = nullptr);

    /// The line in which the signs are visible.
    void setCurrentLine(const QTextBlock &block);
    void setZoom(int zoom);

protected:
    void highlightBlock(const QString &text) override;

private:
    QTextBlock m_current;
    int m_zoom = 0;
};
