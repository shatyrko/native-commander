#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>
#include <QStringList>

/// The colours of one theme. Everything else is a mixture of these.
struct Colors {
    bool dark = true;
    QColor window; ///< Behind the cards.
    QColor side;   ///< Places and other panels beside the panes.
    QColor pane;   ///< A pane.
    QColor raised; ///< Menus and dialogs.
    QColor text;   ///< Names and buttons.
    QColor second; ///< Sizes, dates, captions.
    QColor quiet;  ///< Hints. Never for icons.
    QColor icon;
    QColor accent;
    QColor onAccent;
    QColor danger;
    QColor warning;
    QColor good;
    QColor outline; ///< Around a card.

    /// The text colour with this strength, from 0 to 1: for plates, lines and hovered buttons.
    QColor tint(double strength) const;
};

QColor mixed(const QColor &from, const QColor &to, double share);
QColor withAlpha(QColor color, double alpha);

/// How the whole program looks. There is one; every widget asks it while it draws.
class Theme : public QObject {
    Q_OBJECT

public:
    enum class Mode { Auto, Light, Dark };
    /// How the selected pane is shown.
    enum class PaneStyle { Outline, Painted };

    static Theme &the();
    static QStringList names();

    const Colors &colors() const { return m_colors; }

    void setMode(Mode mode);
    void setName(const QString &name);
    /// An invalid colour means the accent of the theme.
    void setAccent(const QColor &accent);
    void setPaneStyle(PaneStyle style);
    void setZoom(int percent);

    Mode mode() const { return m_mode; }
    QString name() const { return m_name; }
    QColor accent() const { return m_accent; }
    PaneStyle paneStyle() const { return m_paneStyle; }
    int zoom() const { return m_zoom; }

    /// The colours of a theme, for its picture in the settings.
    static Colors colorsOf(const QString &name, bool dark, const QColor &accent = {});

signals:
    void changed();

private:
    Theme();
    void update();

    Mode m_mode = Mode::Auto;
    QString m_name;
    QColor m_accent;
    PaneStyle m_paneStyle = PaneStyle::Outline;
    int m_zoom = 100;
    Colors m_colors;
};

/// A length of the design in pixels of the window, with the zoom of the person.
int px(double length);
/// The same without rounding, for lines and curves.
double pxf(double length);

enum class Weight { Normal = 400, Medium = 500, Bold = 600 };

/// The six sizes of text: 12, 13, 14, 16, 18 and 20.
QFont uiFont(int size, Weight weight = Weight::Normal);
QFont monoFont(int size);
