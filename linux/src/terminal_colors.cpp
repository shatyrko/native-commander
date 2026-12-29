#include "terminal_colors.h"

#include "theme.h"

#include <array>
#include <cmath>

using namespace Qt::StringLiterals;

namespace {

using Named = std::array<QRgb, 16>;

struct Recipe {
    const char *name;
    Named dark;
    Named light;
};

/// Black, red, green, yellow, blue, magenta, cyan, white, and the same in bright. On a light ground
/// "white" is a gray, because programs write with it.
constexpr std::array recipes{
    Recipe{"Native",
           {0x2b3032, 0xff6961, 0x5fcf8f, 0xf0c04a, 0x5aa9ff, 0xc792ea, 0x56c8d8, 0xcdd3d1,
            0x7a8482, 0xff8a83, 0x85dfab, 0xf7d57e, 0x8cc4ff, 0xdab4f2, 0x86dbe7, 0xf4f7f6},
           {0x1c2220, 0xc62f2b, 0x1c7f4f, 0x946200, 0x0a62c8, 0x8a3fb8, 0x0b7a8a, 0x66706d,
            0x5a6562, 0xd64540, 0x24935d, 0xa87200, 0x1f78e0, 0x9f55cc, 0x148c9e, 0x808a87}},
    Recipe{"GitHub",
           {0x484f58, 0xff7b72, 0x3fb950, 0xd29922, 0x58a6ff, 0xbc8cff, 0x39c5cf, 0xb1bac4,
            0x6e7681, 0xffa198, 0x56d364, 0xe3b341, 0x79c0ff, 0xd2a8ff, 0x56d4dd, 0xffffff},
           {0x24292f, 0xcf222e, 0x116329, 0x4d2d00, 0x0969da, 0x8250df, 0x1b7c83, 0x6e7781,
            0x57606a, 0xa40e26, 0x1a7f37, 0x633c01, 0x218bff, 0xa475f9, 0x3192aa, 0x8c959f}},
    Recipe{"Catppuccin",
           {0x45475a, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xbac2de,
            0x585b70, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xa6adc8},
           {0x5c5f77, 0xd20f39, 0x40a02b, 0xdf8e1d, 0x1e66f5, 0xea76cb, 0x179299, 0x7c7f93,
            0x6c6f85, 0xd20f39, 0x40a02b, 0xdf8e1d, 0x1e66f5, 0xea76cb, 0x179299, 0x8c8fa1}},
    Recipe{"Dracula",
           {0x21222c, 0xff5555, 0x50fa7b, 0xf1fa8c, 0xbd93f9, 0xff79c6, 0x8be9fd, 0xf8f8f2,
            0x6272a4, 0xff6e6e, 0x69ff94, 0xffffa5, 0xd6acff, 0xff92df, 0xa4ffff, 0xffffff},
           {0x282a36, 0xcb3a2a, 0x14710a, 0x846e15, 0x644ac9, 0xa3144d, 0x036a96, 0x6c6e80,
            0x635d97, 0xd74c3d, 0x198d0c, 0x9e841a, 0x7862d0, 0xbf185a, 0x047fb4, 0x8a8ca0}},
    Recipe{"Nord",
           {0x3b4252, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x88c0d0, 0xe5e9f0,
            0x616e88, 0xd0737c, 0xb4cd9f, 0xf0d6a2, 0x97b4d1, 0xc5a3bf, 0x8fbcbb, 0xeceff4},
           {0x2e3440, 0xa9434d, 0x4f7638, 0x8a6414, 0x3f6b99, 0x865682, 0x2f7183, 0x68748c,
            0x5a657b, 0xbf616a, 0x5f8a46, 0xa0761d, 0x5e81ac, 0x9b6a96, 0x3d8599, 0x7f8aa1}},
    Recipe{"Solarized",
           {0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
            0x586e75, 0xe8605d, 0x9fb31a, 0xcfa21f, 0x55a6e0, 0xe0629f, 0x52bdb5, 0xfdf6e3},
           {0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0x7b8c8f,
            0x586e75, 0xcb4b16, 0x728400, 0x9c7600, 0x1f78b8, 0x6c71c4, 0x208a82, 0x93a1a1}},
    Recipe{"Material",
           {0x3a3b42, 0xf28b82, 0x81c995, 0xfdd663, 0x8ab4f8, 0xd7aefb, 0x78d9ec, 0xd5d5da,
            0x7f8089, 0xf6aea9, 0xa8dab5, 0xfde293, 0xaecbfa, 0xe4c6fc, 0xa1e4f2, 0xffffff},
           {0x1d1b20, 0xb3261e, 0x146c2e, 0x7a5900, 0x0b57d0, 0x7d3cbd, 0x006a77, 0x6b6872,
            0x5d5a64, 0xc5372f, 0x1f8540, 0x936c00, 0x2f6fe0, 0x9254d0, 0x0e8293, 0x85828d}},
    Recipe{"One Dark Pro",
           {0x3f4451, 0xe06c75, 0x98c379, 0xe5c07b, 0x61afef, 0xc678dd, 0x56b6c2, 0xd7dae0,
            0x6b7280, 0xf08a92, 0xb0d696, 0xefd19a, 0x86c3f4, 0xd798e8, 0x7bcad4, 0xffffff},
           {0x383a42, 0xe45649, 0x50a14f, 0xc18401, 0x4078f2, 0xa626a4, 0x0184bc, 0x7a7c84,
            0x696c77, 0xca3f33, 0x3f8a3e, 0xa06d00, 0x2f62d0, 0x8b1f89, 0x016d9c, 0x8e9097}},
    Recipe{"Tokyo Night",
           {0x32344a, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xa9b1d6,
            0x565f89, 0xff8ea2, 0xb6df8a, 0xecc48b, 0x99b8f9, 0xcdb4f9, 0xa2dcff, 0xc0caf5},
           {0x343b58, 0x8c4351, 0x385f0d, 0x8f5e15, 0x34548a, 0x5a4a78, 0x0f4b6e, 0x6a6f85,
            0x565a6e, 0xa3485a, 0x4a7a14, 0xa16e1f, 0x2e5fc9, 0x7a5fae, 0x166f9f, 0x80859a}},
};

double brightness(QRgb color) {
    const auto part = [](int value) {
        const double share = value / 255.0;
        return share <= 0.04045 ? share / 12.92 : std::pow((share + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * part(qRed(color)) + 0.7152 * part(qGreen(color)) + 0.0722 * part(qBlue(color));
}

/// The colour, moved towards black or white until it can be read. It keeps its character.
QRgb readable(QRgb color, QRgb ground, double least) {
    const QColor to = brightness(ground) < 0.2 ? Qt::white : Qt::black;
    QColor best(color);
    for (int step = 0; step < 40 && contrast(best.rgb(), ground) < least; ++step)
        best = mixed(best, to, 0.05);
    return best.rgb();
}

} // namespace

double contrast(QRgb one, QRgb other) {
    const double a = brightness(one);
    const double b = brightness(other);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

NcPalette terminalPalette(const QString &theme, bool dark) {
    const Recipe *chosen = recipes.data();
    for (const Recipe &recipe : recipes)
        if (theme == QLatin1StringView(recipe.name))
            chosen = &recipe;
    const Colors colors = Theme::colorsOf(theme, dark);
    const QRgb ground = colors.side.rgb();
    NcPalette palette{};
    const Named &named = dark ? chosen->dark : chosen->light;
    for (size_t i = 0; i < named.size(); ++i) {
        // Black on a dark ground is meant as a ground itself. Bright black is what hints are
        // written in.
        const bool isBlack = i == 0 && dark;
        palette.named[i] =
            (isBlack ? named[i] : readable(named[i], ground, i == 8 ? 3.0 : 3.8)) & 0xffffff;
    }
    const QColor text = mixed(colors.side, withAlpha(colors.text, 1), colors.text.alphaF());
    palette.foreground = text.rgb() & 0xffffff;
    palette.background = ground & 0xffffff;
    palette.cursor = colors.accent.rgb() & 0xffffff;
    return palette;
}

NcPalette terminalPalette() {
    const Theme &theme = Theme::the();
    NcPalette palette = terminalPalette(theme.name(), theme.colors().dark);
    palette.cursor = theme.colors().accent.rgb() & 0xffffff;
    return palette;
}
