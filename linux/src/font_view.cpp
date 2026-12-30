#include "font_view.h"

#include "theme.h"
#include "thin_scroll_bar.h"

#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {

/// In these sizes the first sentence is shown.
constexpr std::array sizes{40, 28, 20, 16, 13};
/// In this one the others are.
constexpr int otherSize = 24;
/// So many signs of a font without letters are shown.
constexpr int mostSigns = 400;

bool has(const QRawFont &font, const QString &text) {
    const QList<uint> all = text.toUcs4();
    return std::ranges::all_of(
        all, [&font](uint sign) { return sign == u' ' || font.supportsCharacter(sign); });
}

/// The signs side by side, with the distances that the font wants.
QGlyphRun placed(const QRawFont &font, const QString &text, double &width) {
    const QList<quint32> glyphs = font.glyphIndexesForString(text);
    const QList<QPointF> steps = font.advancesForGlyphIndexes(glyphs, QRawFont::KernedAdvances);
    QList<QPointF> places;
    places.reserve(glyphs.size());
    QPointF at;
    for (const QPointF &step : steps) {
        places.append(at);
        at += step;
    }
    QGlyphRun run;
    run.setRawFont(font);
    run.setGlyphIndexes(glyphs);
    run.setPositions(places);
    width = at.x();
    return run;
}

} // namespace

FontView::FontView(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setContextMenuPolicy(Qt::NoContextMenu);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&Theme::the(), &Theme::changed, this, &FontView::build);
}

bool FontView::showFont(const QByteArray &contents) {
    m_samples.clear();
    m_signs.clear();
    m_font = QRawFont(contents, 20);
    if (!m_font.isValid()) {
        m_page = {};
        return false;
    }
    m_title = m_font.familyName();
    if (const QString style = m_font.styleName(); !style.isEmpty())
        m_title += u"  "_s + style;
    // Sentences with every letter of an alphabet, or with those that are often missing.
    for (const QString &sentence : {u"The quick brown fox jumps over the lazy dog"_s,
                                    u"Zwölf Boxkämpfer jagen Viktor über den großen Deich"_s,
                                    u"Щастям б’єш жук їх глицю в фон й ґедзь пріч"_s,
                                    u"Съешь же ещё этих мягких французских булок, да выпей чаю"_s,
                                    u"Ξεσκεπάζω την ψυχοφθόρα βδελυγμία"_s,
                                    u"0123456789  ( ) [ ] { } + − × = % & @ # € ! ?"_s})
        if (has(m_font, sentence))
            m_samples << sentence;
    if (m_samples.size() < 2) {
        // Letters are in the sentence already.
        for (char32_t sign = m_samples.isEmpty() ? 0x21 : 0xA1;
             sign < 0x1FB00 && m_signs.size() < mostSigns; ++sign)
            if (!(sign >= 0xD800 && sign < 0xE000) && !(sign >= 0x7F && sign <= 0xA0) &&
                !QChar::isMark(sign) && m_font.supportsCharacter(sign))
                m_signs.append(sign);
    }
    build();
    verticalScrollBar()->setValue(0);
    return true;
}

void FontView::setZoom(int zoom) {
    m_zoom = zoom;
    build();
}

QStringList FontView::samples() const {
    return m_samples;
}

void FontView::build() {
    m_page = m_font.isValid() ? pageFor(viewport()->width()) : Page();
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(28));
    verticalScrollBar()->setRange(0, qMax(0, m_page.height - viewport()->height()));
    viewport()->update();
}

FontView::Page FontView::pageFor(int full) const {
    Page page;
    const double width = full - px(12);
    double top = px(2);
    if (!m_font.isValid())
        return page;
    const auto sized = [this](double size) {
        QRawFont font = m_font;
        font.setPixelSize(pxf(size * (1 + 0.1 * m_zoom)));
        return font;
    };
    const auto words = [&](const QString &text) {
        const QFontMetrics metrics(uiFont(12));
        page.lines.append({{0, top + metrics.ascent()}, {}, text});
        top += metrics.height() + px(2);
    };
    // Lines break between words. What is still too long is cut off by the edge.
    const auto sentence = [&](const QString &text, const QRawFont &font) {
        const double height = (font.ascent() + font.descent()) * 1.12;
        QString line;
        QGlyphRun fitting;
        const auto finish = [&] {
            page.lines.append({{0, top + font.ascent()}, fitting, {}});
            top += height;
        };
        for (const QString &word : text.split(u' ')) {
            const QString longer = line.isEmpty() ? word : line + u' ' + word;
            double needed = 0;
            QGlyphRun run = placed(font, longer, needed);
            if (needed > width && !line.isEmpty()) {
                finish();
                line = word;
                fitting = placed(font, word, needed);
            } else {
                line = longer;
                fitting = run;
            }
        }
        finish();
    };

    if (!m_samples.isEmpty()) {
        for (const int size : sizes) {
            words(QString::number(size));
            sentence(m_samples.constFirst(), sized(size));
            top += px(8);
        }
        top += px(8);
        for (const QString &sample : m_samples.sliced(1)) {
            sentence(sample, sized(otherSize));
            top += px(10);
        }
    }
    if (!m_signs.isEmpty()) {
        const QRawFont font = sized(30);
        const double cell = pxf(52 * (1 + 0.1 * m_zoom));
        const int columns = qMax(1, static_cast<int>(width / cell));
        for (qsizetype i = 0; i < m_signs.size(); ++i) {
            double wide = 0;
            const QGlyphRun run = placed(font, QString::fromUcs4(&m_signs.at(i), 1), wide);
            const double left = static_cast<double>(i % columns) * cell + (cell - wide) / 2;
            const double line = static_cast<double>(i / columns) * cell;
            page.lines.append({{left, top + line + cell * 0.7}, run, {}});
        }
        top += static_cast<double>((m_signs.size() + columns - 1) / columns) * cell;
    }
    page.height = qCeil(top) + px(4);
    return page;
}

void FontView::resizeEvent(QResizeEvent *) {
    build();
}

void FontView::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const int scrolled = verticalScrollBar()->value();
    const QRectF seen = event->rect().adjusted(0, -px(60), 0, px(60)).translated(0, scrolled);
    painter.translate(0, -scrolled);
    painter.setFont(uiFont(12));
    for (const Line &line : std::as_const(m_page.lines)) {
        if (line.at.y() < seen.top() || line.at.y() > seen.bottom())
            continue;
        painter.setPen(line.words.isEmpty() ? colors.text : colors.quiet);
        if (line.words.isEmpty())
            painter.drawGlyphRun(line.at, line.signs);
        else
            painter.drawText(line.at, line.words);
    }
}
