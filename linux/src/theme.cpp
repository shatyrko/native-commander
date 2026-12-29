#include "theme.h"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QStyleHints>

#include <array>

using namespace Qt::StringLiterals;

namespace {

struct Recipe {
    const char *name;
    // dark: window, side, pane, text, accent
    std::array<QRgb, 5> dark;
    // light: the same
    std::array<QRgb, 5> light;
};

constexpr std::array recipes{
    Recipe{"Native",
           {0x161819, 0x1c1f20, 0x232728, 0xe9eceb, 0x0a84ff},
           {0xe4e7e6, 0xf0f2f1, 0xfbfcfb, 0x1c2220, 0x0a6fe0}},
    Recipe{"GitHub",
           {0x010409, 0x0d1117, 0x151b23, 0xe6edf3, 0x2f81f7},
           {0xe6eaef, 0xf6f8fa, 0xffffff, 0x1f2328, 0x0969da}},
    Recipe{"Catppuccin",
           {0x11111b, 0x181825, 0x1e1e2e, 0xcdd6f4, 0xcba6f7},
           {0xdce0e8, 0xe6e9ef, 0xeff1f5, 0x4c4f69, 0x8839ef}},
    Recipe{"Dracula",
           {0x191a21, 0x21222c, 0x282a36, 0xf8f8f2, 0xbd93f9},
           {0xe2e2ec, 0xeeeef5, 0xf8f8fc, 0x282a36, 0x7c4bd6}},
    Recipe{"Nord",
           {0x242933, 0x2e3440, 0x343b48, 0xe5e9f0, 0x88c0d0},
           {0xd8dee9, 0xe5e9f0, 0xf2f4f8, 0x2e3440, 0x3d7a96}},
    Recipe{"Solarized",
           {0x001f27, 0x002b36, 0x073642, 0xdfe6dc, 0x268bd2},
           {0xe4ddc8, 0xeee8d5, 0xfdf6e3, 0x3f545b, 0x1f78b8}},
    Recipe{"Material",
           {0x101114, 0x18191d, 0x202126, 0xe6e6ea, 0xbb86fc},
           {0xe5e4ea, 0xf1f0f6, 0xfdfcff, 0x1d1b20, 0x6750a4}},
    Recipe{"One Dark Pro",
           {0x1e2228, 0x21252b, 0x282c34, 0xd7dae0, 0x61afef},
           {0xe2e3e6, 0xeeeff1, 0xfafafa, 0x383a42, 0x3b6fe0}},
    Recipe{"Tokyo Night",
           {0x11121a, 0x16161e, 0x1a1b26, 0xc8d0f0, 0x7aa2f7},
           {0xcdcfd9, 0xd8dae4, 0xe6e7ed, 0x343b58, 0x2e5fc9}},
};

/// Black or white, whichever can be read better on this colour.
QColor readableOn(const QColor &color) {
    const double light = 0.299 * color.redF() + 0.587 * color.greenF() + 0.114 * color.blueF();
    return light > 0.62 ? QColor(0x10, 0x12, 0x14) : QColor(Qt::white);
}

} // namespace

QColor mixed(const QColor &from, const QColor &to, double share) {
    const auto part = [share](double a, double b) {
        return static_cast<float>(a + (b - a) * share);
    };
    return QColor::fromRgbF(part(from.redF(), to.redF()), part(from.greenF(), to.greenF()),
                            part(from.blueF(), to.blueF()), part(from.alphaF(), to.alphaF()));
}

QColor withAlpha(QColor color, double alpha) {
    color.setAlphaF(static_cast<float>(alpha));
    return color;
}

QColor Colors::tint(double strength) const {
    return withAlpha(text, strength);
}

Theme &Theme::the() {
    static Theme theme;
    return theme;
}

QStringList Theme::names() {
    QStringList names;
    for (const Recipe &recipe : recipes)
        names << QString::fromLatin1(recipe.name);
    return names;
}

Theme::Theme() : m_name(names().constFirst()) {
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &Theme::update);
    update();
}

Colors Theme::colorsOf(const QString &name, bool dark, const QColor &accent) {
    const Recipe *chosen = recipes.data();
    for (const Recipe &recipe : recipes)
        if (name == QLatin1StringView(recipe.name))
            chosen = &recipe;
    const auto &from = dark ? chosen->dark : chosen->light;

    Colors colors;
    colors.dark = dark;
    colors.window = QColor(from[0]);
    colors.side = QColor(from[1]);
    colors.pane = QColor(from[2]);
    const QColor ink(from[3]);
    colors.raised =
        dark ? mixed(colors.pane, Qt::white, 0.035) : mixed(colors.pane, Qt::white, 0.5);
    colors.text = withAlpha(ink, dark ? 0.94 : 0.92);
    colors.second = withAlpha(ink, dark ? 0.64 : 0.68);
    colors.quiet = withAlpha(ink, dark ? 0.40 : 0.48);
    colors.icon = withAlpha(ink, 0.86);
    colors.accent = accent.isValid() ? accent : QColor(from[4]);
    colors.onAccent = readableOn(colors.accent);
    colors.danger = dark ? QColor(0xff, 0x5f, 0x57) : QColor(0xd1, 0x2d, 0x2a);
    colors.warning = dark ? QColor(0xf5, 0xb8, 0x3d) : QColor(0xb3, 0x6b, 0x00);
    colors.good = dark ? QColor(0x4c, 0xc3, 0x8a) : QColor(0x1f, 0x85, 0x54);
    colors.outline = dark ? QColor(0xa8, 0x8b, 0xfa) : QColor(0x7c, 0x5c, 0xe0);
    return colors;
}

void Theme::update() {
    const bool dark = m_mode == Mode::Auto
                          ? QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light
                          : m_mode == Mode::Dark;
    m_colors = colorsOf(m_name, dark, m_accent);
    emit changed();
}

void Theme::setMode(Mode mode) {
    m_mode = mode;
    update();
}

void Theme::setName(const QString &name) {
    m_name = names().contains(name) ? name : names().constFirst();
    update();
}

void Theme::setAccent(const QColor &accent) {
    m_accent = accent;
    update();
}

void Theme::setPaneStyle(PaneStyle style) {
    m_paneStyle = style;
    update();
}

void Theme::setZoom(int percent) {
    m_zoom = qBound(50, percent, 300);
    update();
}

double pxf(double length) {
    return length * Theme::the().zoom() / 100.0;
}

int px(double length) {
    return qRound(pxf(length));
}

QFont uiFont(int size, Weight weight) {
    QFont font = QGuiApplication::font();
    font.setPixelSize(px(size));
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

QFont monoFont(int size) {
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(px(size));
    return font;
}
