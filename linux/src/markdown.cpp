#include "markdown.h"

#include "format.h"
#include "highlighter.h"
#include "preview.h"
#include "theme.h"

#include <QTextBlock>
#include <QTextCursor>
#include <QTextOption>
#include <QTextTable>
#include <QUrl>

#include <array>

QVariant pictureForPage(const QByteArray &folder, const QUrl &name, int widest) {
    if (folder.isEmpty() || !(name.isRelative() || name.isLocalFile()))
        return {};
    const QString path =
        name.isLocalFile() ? name.toLocalFile() : QUrl::fromPercentEncoding(name.path().toUtf8());
    const Preview picture =
        loadPreview(path.startsWith(u'/') ? path.toUtf8() : joined(folder, path.toUtf8()));
    return picture.picture.width() > widest
               ? picture.picture.scaledToWidth(widest, Qt::SmoothTransformation)
               : picture.picture;
}

QVariant PageDocument::loadResource(int type, const QUrl &name) {
    if (type != ImageResource)
        return {};
    const QVariant picture =
        pictureForPage(folder, name, qMax(px(200), qRound(textWidth()) - px(40)));
    if (!picture.value<QImage>().isNull())
        return picture;
    // Otherwise a sign for a broken picture would be drawn.
    QImage nothing(1, 1, QImage::Format_ARGB32);
    nothing.fill(Qt::transparent);
    return nothing;
}

void PageDocument::setReadme(const Readme &readme, int size, int zoom) {
    QTextOption option = defaultTextOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setDefaultTextOption(option);
    if (readme.isMarkdown) {
        setDefaultFont(uiFont(size + zoom));
        setMarkdown(readme.text);
        styleMarkdown(this, zoom + size - 16);
        QTextCursor cursor(this);
        for (QTextBlock block = begin(); block.isValid(); block = block.next()) {
            if (!block.blockFormat().nonBreakableLines())
                continue;
            cursor.setPosition(block.position());
            QTextBlockFormat format;
            format.setNonBreakableLines(false);
            cursor.mergeBlockFormat(format);
        }
    } else {
        setDefaultFont(monoFont(size - 2 + zoom));
        setPlainText(readme.text);
    }
    setDocumentMargin(px(8));
}

void styleMarkdown(QTextDocument *document, int zoom) {
    const Colors &colors = Theme::the().colors();
    const CodeColors code = codeColors(colors.dark);
    const std::array<QColor, 6> headings{code.name,   code.keyword, code.string,
                                         code.number, code.name,    code.comment};
    document->setDocumentMargin(px(12));
    QTextCursor cursor(document);
    const auto isCodeBlock = [](const QTextBlock &block) {
        const QTextBlockFormat format = block.blockFormat();
        return block.isValid() &&
               (format.hasProperty(QTextFormat::BlockCodeFence) ||
                format.hasProperty(QTextFormat::BlockCodeLanguage) || format.nonBreakableLines());
    };
    cursor.beginEditBlock();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        cursor.setPosition(block.position());
        QTextBlockFormat format = block.blockFormat();
        const int level = format.headingLevel();
        const bool isCode = isCodeBlock(block);
        if (level > 0) {
            format.setTopMargin(px(level <= 2 ? 22 : 16));
            format.setBottomMargin(px(8));
            QTextCharFormat text;
            constexpr std::array sizes{28, 23, 19, 17, 16, 15};
            const auto index = static_cast<size_t>(qBound(1, level, 6) - 1);
            text.setProperty(QTextFormat::FontPixelSize, px(sizes.at(index) + zoom));
            text.setForeground(headings.at(index));
            text.setFontWeight(QFont::DemiBold);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(text);
        } else if (isCode) {
            format.setBackground(colors.tint(0.06));
            format.setLeftMargin(px(8));
            format.setBottomMargin(isCodeBlock(block.next()) ? 0 : px(14));
            QTextCharFormat text;
            text.setFont(monoFont(13 + zoom));
            text.setForeground(code.string);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(text);
        } else if (cursor.currentTable()) {
            format.setLineHeight(125, QTextBlockFormat::ProportionalHeight);
        } else {
            if (!block.textList())
                format.setBottomMargin(px(10));
            format.setLineHeight(140, QTextBlockFormat::ProportionalHeight);
        }
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    for (QTextFrame *frame : document->rootFrame()->childFrames()) {
        auto *table = qobject_cast<QTextTable *>(frame);
        if (!table)
            continue;
        QTextTableFormat format = table->format();
        format.setBorderCollapse(true);
        format.setBorder(1);
        format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
        // Without a transparent color, because the lines of two cells lie on each other.
        format.setBorderBrush(mixed(colors.pane, colors.text, 0.22));
        format.setCellPadding(px(6));
        format.setCellSpacing(0);
        format.setBottomMargin(px(14));
        table->setFormat(format);
        for (int column = 0; column < table->columns(); ++column) {
            QTextTableCell cell = table->cellAt(0, column);
            QTextCharFormat head = cell.format();
            head.setBackground(colors.tint(0.06));
            cell.setFormat(head);
        }
    }
    // Code inside of a line.
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            if (!part.charFormat().fontFixedPitch() || block.blockFormat().nonBreakableLines())
                continue;
            cursor.setPosition(part.position());
            cursor.setPosition(part.position() + part.length(), QTextCursor::KeepAnchor);
            QTextCharFormat text;
            text.setFontFamilies(monoFont(13).families());
            text.setForeground(code.string);
            text.setBackground(colors.tint(0.08));
            cursor.mergeCharFormat(text);
        }
    }
    cursor.endEditBlock();
}
