#pragma once

#include <QAbstractScrollArea>
#include <QByteArray>
#include <QGlyphRun>
#include <QRawFont>

/// What the letters of a font look like: its name, a sentence in several sizes and alphabets, and
/// its signs. The font is not installed for that.
class FontView : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit FontView(QWidget *parent = nullptr);

    /// The contents of the file. Says whether it could be read.
    bool showFont(const QByteArray &contents);
    void setZoom(int zoom);
    QString title() const { return m_title; }
    int heightFor(int width) const { return pageFor(width).height; }
    /// The sentences that are shown, for tests.
    QStringList samples() const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    /// Signs of the font, or words of the program about it.
    struct Line {
        QPointF at; ///< The left end of the line on which the letters stand.
        QGlyphRun signs;
        QString words;
    };
    struct Page {
        QList<Line> lines;
        int height = 0;
    };

    Page pageFor(int width) const;
    void build();

    QRawFont m_font;
    QString m_title;
    /// Only signs that the font has.
    QStringList m_samples;
    QList<char32_t> m_signs;
    Page m_page;
    int m_zoom = 0;
};
