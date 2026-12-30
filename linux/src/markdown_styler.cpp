#include "markdown_styler.h"

#include "highlighter.h"
#include "theme.h"

#include <QRegularExpression>
#include <QTextDocument>

#include <array>

using namespace Qt::StringLiterals;

namespace {

/// Stands in for what is already understood, so that nothing else is found in it. It is no letter
/// and no space.
constexpr QChar taken(0x01);

void add(QList<quint16> &parts, qsizetype from, qsizetype length, quint16 what) {
    for (qsizetype at = from; at < from + length; ++at)
        parts[at] |= what;
}

/// Goes through all places where `pattern` fits. Its first group is the sign before, the second is
/// what a person reads, and the third is the sign after it.
void take(MarkdownLine &line, QString &rest, const QRegularExpression &pattern, quint16 what,
          bool isWhole) {
    for (qsizetype at = 0;;) {
        const QRegularExpressionMatch match = pattern.match(rest, at);
        if (!match.hasMatch())
            return;
        add(line.parts, match.capturedStart(1), match.capturedLength(1), PartSign);
        add(line.parts, match.capturedStart(2), match.capturedLength(2), what);
        add(line.parts, match.capturedStart(3), match.capturedLength(3), PartSign);
        const auto cover = [&](int group) {
            for (qsizetype i = match.capturedStart(group); i < match.capturedEnd(group); ++i)
                rest[i] = taken;
        };
        cover(1);
        cover(3);
        if (isWhole)
            cover(2);
        at = qMax(at + 1, match.capturedEnd(1));
    }
}

} // namespace

MarkdownLine markdownLine(const QString &text) {
    MarkdownLine line;
    line.parts.fill(0, text.size());
    QString rest = text;

    static const QRegularExpression heading(u"^ {0,3}(#{1,6})(?:\\s+|$)"_s);
    static const QRegularExpression rule(u"^ {0,3}([-*_])(?:\\s*\\1){2,}\\s*$"_s);
    static const QRegularExpression quote(u"^(?: {0,3}>\\s?)+"_s);
    static const QRegularExpression item(u"^\\s*([-*+]|\\d{1,9}[.)])\\s+(\\[[ xX]\\]\\s)?"_s);
    if (rule.match(text).hasMatch()) {
        line.isRule = true;
        add(line.parts, 0, text.size(), PartPale);
        return line;
    }
    qsizetype start = 0;
    if (const auto found = heading.match(text); found.hasMatch()) {
        line.heading = static_cast<int>(found.capturedLength(1));
        start = found.capturedEnd();
        add(line.parts, 0, start, PartSign);
    } else {
        if (const auto quoted = quote.match(text); quoted.hasMatch()) {
            start = quoted.capturedEnd();
            add(line.parts, 0, text.size(), PartPale);
            add(line.parts, 0, start, PartBullet);
        }
        if (const auto listed = item.match(text.sliced(start)); listed.hasMatch()) {
            add(line.parts, start, listed.capturedLength(), PartBullet);
            if (listed.captured(2).contains(u'x', Qt::CaseInsensitive))
                add(line.parts, start + listed.capturedEnd(),
                    text.size() - start - listed.capturedEnd(), PartPale);
            start += listed.capturedEnd();
        } else if (text.trimmed().startsWith(u'|')) {
            add(line.parts, 0, text.size(), PartTable);
        }
    }
    for (qsizetype at = 0; at < start; ++at)
        rest[at] = taken;

    // What is written as code or as an address has no other signs in it, so these come first.
    static const QRegularExpression code(u"(?<!`)(`+)(?!`)(.+?)(?<!`)(\\1)(?!`)"_s);
    static const QRegularExpression escaped(uR"((\\)([!-/:-@\[-`{-~])())"_s);
    static const QRegularExpression link(
        uR"((!?\[)([^\[\]]*)(\]\([^()]*(?:\([^()]*\)[^()]*)*\)))"_s);
    static const QRegularExpression angled(u"(<)((?:https?://|mailto:)[^<>\\s]+)(>)"_s);
    static const QRegularExpression address(u"()(https?://[^\\s\\x01<>]+)()"_s);
    static const QRegularExpression bold(u"(\\*\\*)(?=\\S)(.+?)(?<=\\S)(\\*\\*)"_s);
    static const QRegularExpression bold2(u"(?<!\\w)(__)(?=\\S)(.+?)(?<=\\S)(__)(?!\\w)"_s);
    static const QRegularExpression italic(
        u"(?<!\\*)(\\*)(?![\\s*])([^*]+?)(?<![\\s*])(\\*)(?!\\*)"_s);
    static const QRegularExpression italic2(u"(?<!\\w)(_)(?=\\S)([^_]+?)(?<=\\S)(_)(?!\\w)"_s);
    static const QRegularExpression struck(u"(~~)(?=\\S)(.+?)(?<=\\S)(~~)"_s);
    take(line, rest, code, PartCode, true);
    take(line, rest, escaped, 0, true);
    take(line, rest, link, PartLink, false);
    take(line, rest, angled, PartLink, true);
    take(line, rest, address, PartLink, true);
    take(line, rest, bold, PartBold, false);
    take(line, rest, bold2, PartBold, false);
    take(line, rest, italic, PartItalic, false);
    take(line, rest, italic2, PartItalic, false);
    take(line, rest, struck, PartStruck, false);
    return line;
}

MarkdownStyler::MarkdownStyler(QObject *parent) : QSyntaxHighlighter(parent) {}

void MarkdownStyler::setCurrentLine(const QTextBlock &block) {
    if (block == m_current)
        return;
    const QTextBlock before = std::exchange(m_current, block);
    if (before.isValid() && before.document() == document())
        rehighlightBlock(before);
    if (block.isValid())
        rehighlightBlock(block);
}

void MarkdownStyler::setZoom(int zoom) {
    m_zoom = zoom;
}

void MarkdownStyler::highlightBlock(const QString &text) {
    const Colors &colors = Theme::the().colors();
    const CodeColors code = codeColors(colors.dark);
    const QStringList mono = monoFont(13).families();
    enum { Usual = 0, InTicks = 1, InWaves = 2 };
    const QString trimmed = text.trimmed();
    const int before = qMax(0, previousBlockState());
    const bool ticks = trimmed.startsWith("```"_L1);
    const bool waves = trimmed.startsWith("~~~"_L1);
    const bool isEnd = (before == InTicks && ticks) || (before == InWaves && waves);
    const bool isBegin = before == Usual && (ticks || waves);
    setCurrentBlockState(isEnd ? Usual : isBegin ? (ticks ? InTicks : InWaves) : before);
    if (before != Usual || isBegin) {
        QTextCharFormat format;
        format.setFontFamilies(mono);
        format.setProperty(QTextFormat::FontPixelSize, px(13 + m_zoom));
        format.setForeground(isBegin || isEnd ? colors.quiet : code.string);
        setFormat(0, static_cast<int>(text.size()), format);
        return;
    }

    const MarkdownLine line = markdownLine(text);
    const bool isCurrent = currentBlock() == m_current;
    QTextCharFormat usual;
    if (line.heading > 0) {
        // As in the finished page.
        constexpr std::array sizes{28, 23, 19, 17, 16, 15};
        const std::array<QColor, 6> inks{code.name,   code.keyword, code.string,
                                         code.number, code.name,    code.comment};
        const auto level = static_cast<size_t>(line.heading - 1);
        usual.setProperty(QTextFormat::FontPixelSize, px(sizes.at(level) + m_zoom));
        usual.setForeground(inks.at(level));
        usual.setFontWeight(QFont::DemiBold);
    }
    for (qsizetype from = 0; from < text.size();) {
        const quint16 what = line.parts.at(from);
        qsizetype to = from + 1;
        while (to < text.size() && line.parts.at(to) == what)
            ++to;
        QTextCharFormat format = usual;
        if (what & PartPale)
            format.setForeground(colors.second);
        if (what & PartBullet)
            format.setForeground(colors.accent);
        if (what & PartBold)
            format.setFontWeight(QFont::Bold);
        if (what & PartItalic)
            format.setFontItalic(true);
        if (what & PartStruck)
            format.setFontStrikeOut(true);
        if (what & PartLink)
            format.setForeground(colors.accent);
        if (what & (PartCode | PartTable)) {
            format.setFontFamilies(mono);
            if (line.heading == 0)
                format.setProperty(QTextFormat::FontPixelSize, px(14 + m_zoom));
        }
        if (what & PartCode) {
            format.setForeground(code.string);
            format.setBackground(colors.tint(0.08));
        }
        if (what & PartSign) {
            format.setForeground(colors.quiet);
            format.setFontStrikeOut(false);
            format.clearBackground();
            if (!isCurrent) {
                // Nothing can take a character out of a line, but it can be as small as nothing.
                format.setProperty(QTextFormat::FontPixelSize, 1);
                format.setFontStretch(1);
                format.setForeground(Qt::transparent);
            }
        }
        setFormat(static_cast<int>(from), static_cast<int>(to - from), format);
        from = to;
    }
}
