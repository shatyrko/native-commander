#include "icons.h"

#include "theme.h"

#include <QHash>
#include <QPainterPath>

#include <cmath>
#include <map>
#include <tuple>

using namespace Qt::StringLiterals;

namespace {

/// Reads the numbers and letters of a drawing. The language is a small part of the paths of SVG:
/// M, L, H, V, C, Z, and O for a circle (middle, radius) and R for a rounded box (corner, size,
/// radius). Small letters count from the last point.
class DrawingReader {
public:
    explicit DrawingReader(const char *text) : m_at(text) {}

    QPainterPath read() {
        QPainterPath path;
        char command = 'M';
        while (skipSpace()) {
            if (std::isalpha(static_cast<unsigned char>(*m_at)))
                command = *m_at++;
            const bool relative = command >= 'a';
            const QPointF from = relative ? path.currentPosition() : QPointF();
            switch (command & ~0x20) {
            case 'M':
                path.moveTo(from + point());
                command = relative ? 'l' : 'L';
                break;
            case 'L':
                path.lineTo(from + point());
                break;
            case 'H':
                path.lineTo(from.x() + number(), path.currentPosition().y());
                break;
            case 'V':
                path.lineTo(path.currentPosition().x(), from.y() + number());
                break;
            case 'C': {
                const QPointF one = from + point();
                const QPointF two = from + point();
                path.cubicTo(one, two, from + point());
                break;
            }
            case 'O': {
                const QPointF middle = point();
                const double radius = number();
                path.addEllipse(middle, radius, radius);
                break;
            }
            case 'R': {
                const QPointF corner = point();
                const QPointF size = point();
                const double radius = number();
                path.addRoundedRect(QRectF(corner, QSizeF(size.x(), size.y())), radius, radius);
                break;
            }
            case 'Z':
                path.closeSubpath();
                break;
            default:
                return path;
            }
        }
        return path;
    }

private:
    bool skipSpace() {
        while (*m_at == ' ' || *m_at == ',')
            ++m_at;
        return *m_at != 0;
    }

    double number() {
        skipSpace();
        char *end = nullptr;
        const double value = std::strtod(m_at, &end);
        m_at = end;
        return value;
    }

    QPointF point() {
        const double x = number();
        return {x, number()};
    }

    const char *m_at;
};

const char *drawing(Icon icon) {
    constexpr const char *sheet = "M14 2.5H7C5.9 2.5 5 3.4 5 4.5V19.5C5 20.6 5.9 21.5 7 21.5H17"
                                  "C18.1 21.5 19 20.6 19 19.5V7.5ZM14 2.5V7.5H19";
    switch (icon) {
    case Icon::None:
        return "";
    case Icon::Alert:
        return "M12 3.5L22 20.5H2ZM12 10V14.5M12 17.4V17.5";
    case Icon::ArrowDown:
        return "M12 5V19M6 13L12 19L18 13";
    case Icon::ArrowLeft:
        return "M15 5L8 12L15 19";
    case Icon::ArrowRight:
        return "M9 5L16 12L9 19";
    case Icon::ArrowUp:
        return "M12 19V5M6 11L12 5L18 11";
    case Icon::Archive:
        return "R3 4 18 5 1.5M5 9V18C5 19.1 5.9 20 7 20H17C18.1 20 19 19.1 19 18V9M10 13H14";
    case Icon::Check:
        return "M5 12.5L10 17.5L19.5 7";
    case Icon::CheckCircle:
        return "O12 12 9M8 12.3L11 15.3L16.2 9.4";
    case Icon::ChevronDown:
        return "M6.5 9.5L12 15L17.5 9.5";
    case Icon::ChevronRight:
        return "M9.5 6.5L15 12L9.5 17.5";
    case Icon::Circle:
        return "O12 12 9";
    case Icon::Clock:
        return "O12 12 9M12 7V12L15.5 14";
    case Icon::Code:
        return "M14 2.5H7C5.9 2.5 5 3.4 5 4.5V19.5C5 20.6 5.9 21.5 7 21.5H17"
               "C18.1 21.5 19 20.6 19 19.5V7.5ZM14 2.5V7.5H19M10.3 11.5L8 14L10.3 16.5"
               "M13.7 11.5L16 14L13.7 16.5";
    case Icon::Command:
        return "M9 9H15V15H9ZM9 9H6.5C4.8 9 3.5 7.7 3.5 6.2C3.5 4.7 4.7 3.5 6.2 3.5"
               "C7.7 3.5 9 4.8 9 6.5ZM15 9V6.5C15 4.8 16.3 3.5 17.8 3.5"
               "C19.3 3.5 20.5 4.7 20.5 6.2C20.5 7.7 19.2 9 17.5 9ZM15 15H17.5"
               "C19.2 15 20.5 16.3 20.5 17.8C20.5 19.3 19.3 20.5 17.8 20.5"
               "C16.3 20.5 15 19.2 15 17.5ZM9 15V17.5C9 19.2 7.7 20.5 6.2 20.5"
               "C4.7 20.5 3.5 19.3 3.5 17.8C3.5 16.3 4.8 15 6.5 15Z";
    case Icon::Copy:
        return "R9 9 12 12 2M5 15H4.5C3.7 15 3 14.3 3 13.5V5C3 3.9 3.9 3 5 3H13.5"
               "C14.3 3 15 3.7 15 4.5V5";
    case Icon::Cut:
        return "O6 6 2.7O6 18 2.7M8.2 7.7L20 18.5M8.2 16.3L20 5.5";
    case Icon::Desktop:
        return "R2.5 4 19 13 2M12 17V21M8 21H16";
    case Icon::Disk:
        return "M2.5 13L6 5.8C6.3 5.3 6.8 5 7.4 5H16.6C17.2 5 17.7 5.3 18 5.8L21.5 13"
               "R2.5 13 19 6.5 1.8M6.3 16.3V16.2M10 16.3V16.2";
    case Icon::Document:
        return sheet;
    case Icon::Download:
        return "M12 4V15M7 10.5L12 15.5L17 10.5M4.5 20H19.5";
    case Icon::Eject:
        return "M12 5L19 14.5H5ZM5 19H19";
    case Icon::Eye:
        return "M2 12C4.3 7.6 7.8 5.3 12 5.3C16.2 5.3 19.7 7.6 22 12C19.7 16.4 16.2 18.7 12 18.7"
               "C7.8 18.7 4.3 16.4 2 12ZO12 12 3";
    case Icon::EyeOff:
        return "M4 4L20 20M9.5 5.6C10.3 5.4 11.1 5.3 12 5.3C16.2 5.3 19.7 7.6 22 12"
               "C21.3 13.4 20.4 14.6 19.4 15.6M6.4 7.2C4.6 8.3 3.1 9.9 2 12"
               "C4.3 16.4 7.8 18.7 12 18.7C13.9 18.7 15.6 18.2 17.1 17.3"
               "M9.9 9.9C8.7 11.1 8.7 12.9 9.9 14.1C11.1 15.3 12.9 15.3 14.1 14.1";
    case Icon::File:
        return sheet;
    case Icon::FilePlus:
        return "M14 2.5H7C5.9 2.5 5 3.4 5 4.5V19.5C5 20.6 5.9 21.5 7 21.5H17"
               "C18.1 21.5 19 20.6 19 19.5V7.5ZM14 2.5V7.5H19M12 11.5V17.5M9 14.5H15";
    case Icon::Film:
        return "R2.5 4.5 19 15 2M7 4.5V19.5M17 4.5V19.5M2.5 9.5H7M2.5 14.5H7M17 9.5H21.5"
               "M17 14.5H21.5M7 12H17";
    case Icon::Folder:
        return "M3 6.5C3 5.4 3.9 4.5 5 4.5H9L11.5 7.5H19C20.1 7.5 21 8.4 21 9.5V17.5"
               "C21 18.6 20.1 19.5 19 19.5H5C3.9 19.5 3 18.6 3 17.5Z";
    case Icon::FolderOpen:
        return "M3 17.5V6.5C3 5.4 3.9 4.5 5 4.5H9L11.5 7.5H17C18.1 7.5 19 8.4 19 9.5V11"
               "M3.4 18.7C3.8 19.2 4.4 19.5 5 19.5H17.6C18.5 19.5 19.3 18.9 19.5 18.1"
               "L21.3 12.6C21.6 11.8 21 11 20.2 11H8.2C7.3 11 6.6 11.5 6.3 12.3L4 18";
    case Icon::FolderPlus:
        return "M3 6.5C3 5.4 3.9 4.5 5 4.5H9L11.5 7.5H19C20.1 7.5 21 8.4 21 9.5V17.5"
               "C21 18.6 20.1 19.5 19 19.5H5C3.9 19.5 3 18.6 3 17.5Z"
               "M12 10.5V16.5M9 13.5H15";
    case Icon::Go:
        return "M4 12H20M14 6L20 12L14 18";
    case Icon::Home:
        return "M3.5 11L12 3.8L20.5 11M5.5 9.5V20H18.5V9.5M10 20V14H14V20";
    case Icon::Image:
        return "R3 4 18 16 2O8.5 9.5 1.7M4 18L10 12.7L13.5 16L16.5 13.2L20.5 17";
    case Icon::Info:
        return "O12 12 9M12 11V16.5M12 7.8V7.7";
    case Icon::Columns:
        return "R3 4 18 16 2.5M9 4V20M15 4V20";
    case Icon::Grid:
        return "R3.5 3.5 7 7 1.5R13.5 3.5 7 7 1.5R3.5 13.5 7 7 1.5R13.5 13.5 7 7 1.5";
    case Icon::Layout:
        return "R3 4 18 16 2.5M12 4V20M12 12H21";
    case Icon::Link:
        return "M10 14C8.6 12.6 8.6 10.4 10 9L13.5 5.5C15 4 17.2 4 18.6 5.4"
               "C20 6.8 20 9 18.5 10.5L17 12M14 10C15.4 11.4 15.4 13.6 14 15L10.5 18.5"
               "C9 20 6.8 20 5.4 18.6C4 17.2 4 15 5.5 13.5L7 12";
    case Icon::List:
        return "M8.5 6H20.5M8.5 12H20.5M8.5 18H20.5M4 6V6.1M4 12V12.1M4 18V18.1";
    case Icon::Lock:
        return "R4.5 10.5 15 10 2M8 10.5V7.5C8 5.3 9.8 3.5 12 3.5C14.2 3.5 16 5.3 16 7.5V10.5";
    case Icon::Menu:
        return "M4 6.5H20M4 12H20M4 17.5H20";
    case Icon::Minus:
        return "M5 12H19";
    case Icon::Move:
        return "M3 12H15M10 7L15 12L10 17M15 4H18.5C19.6 4 20.5 4.9 20.5 6V18"
               "C20.5 19.1 19.6 20 18.5 20H15";
    case Icon::Music:
        return "M9 17.5V5.5L20 3.5V15.5O6.5 17.5 2.5O17.5 15.5 2.5";
    case Icon::OnePane:
        return "R3 4 18 16 2";
    case Icon::Paste:
        return "R8.5 2.5 7 4 1M8.5 4.5H6.5C5.4 4.5 4.5 5.4 4.5 6.5V19.5C4.5 20.6 5.4 21.5 6.5 21.5"
               "H17.5C18.6 21.5 19.5 20.6 19.5 19.5V6.5C19.5 5.4 18.6 4.5 17.5 4.5H15.5"
               "M8.5 12H15.5M8.5 16H13";
    case Icon::Pause:
        return "M8.5 5V19M15.5 5V19";
    case Icon::Pdf:
        return "M14 2.5H7C5.9 2.5 5 3.4 5 4.5V19.5C5 20.6 5.9 21.5 7 21.5H17"
               "C18.1 21.5 19 20.6 19 19.5V7.5ZM14 2.5V7.5H19M8.5 17.5V11.5H11"
               "C12.2 11.5 13 12.3 13 13.3C13 14.3 12.2 15 11 15H8.5";
    case Icon::Pencil:
        return "M4 20L5 15.5L16 4.5C16.8 3.7 18.2 3.7 19 4.5L19.5 5C20.3 5.8 20.3 7.2 19.5 8"
               "L8.5 19ZM14 6.5L17.5 10";
    case Icon::Places:
        return "R3 4 18 16 2M9 4V20";
    case Icon::Play:
        return "M7 4.5L19 12L7 19.5Z";
    case Icon::Plus:
        return "M12 5V19M5 12H19";
    case Icon::Preview:
        return "R3 4 18 16 2.5M9.5 4V20M12 16.5L15 12.5L18 16.5M17.3 8.6V8.5";
    case Icon::Redo:
        return "M15.5 5L20 9.5L15.5 14M20 9.5H9.5C6.5 9.5 4 11.8 4 14.7C4 17.6 6.5 20 9.5 20H13";
    case Icon::Refresh:
        return "M20 12C20 16.4 16.4 20 12 20C8.7 20 5.9 18 4.7 15.2M4 12C4 7.6 7.6 4 12 4"
               "C15.3 4 18.1 6 19.3 8.8M19.8 4V9H14.8M4.2 20V15H9.2";
    case Icon::Rename:
        return "M12 4V20M9 3.5C10.7 3.5 12 4 12 5.5C12 4 13.3 3.5 15 3.5M9 20.5"
               "C10.7 20.5 12 20 12 18.5C12 20 13.3 20.5 15 20.5M8.5 8H4.5C3.4 8 2.5 8.9 2.5 10V14"
               "C2.5 15.1 3.4 16 4.5 16H8.5M15.5 8H19.5C20.6 8 21.5 8.9 21.5 10V14"
               "C21.5 15.1 20.6 16 19.5 16H15.5";
    case Icon::Search:
        return "O10.5 10.5 6.5M15.3 15.3L20.5 20.5";
    case Icon::Server:
        return "R3 4 18 7 2R3 13 18 7 2M7 7.5V7.4M7 16.5V16.4M11 7.5H17M11 16.5H17";
    case Icon::Share:
        return "M12 3V15M7.5 7.5L12 3L16.5 7.5M5 11.5V20H19V11.5";
    case Icon::Sheet:
        return "R3.5 4 17 16 2M3.5 9.3H20.5M3.5 14.6H20.5M9.5 9.3V20";
    case Icon::Sliders:
        return "M4 7H13M18 7H20O15.5 7 2.4M4 17H6M11 17H20O8.5 17 2.4";
    case Icon::Sound:
        return "M11 5L6.5 9H3.5V15H6.5L11 19ZM14.5 9C15.3 9.8 15.7 10.9 15.7 12"
               "C15.7 13.1 15.3 14.2 14.5 15M17.3 6.2C18.9 7.7 19.8 9.8 19.8 12"
               "C19.8 14.2 18.9 16.3 17.3 17.8";
    case Icon::SoundOff:
        return "M11 5L6.5 9H3.5V15H6.5L11 19ZM15.5 9.5L20.5 14.5M20.5 9.5L15.5 14.5";
    case Icon::Star:
        return "M12 3.5L14.6 9L20.6 9.7L16.2 13.8L17.4 19.7L12 16.7L6.6 19.7L7.8 13.8"
               "L3.4 9.7L9.4 9Z";
    case Icon::Swap:
        return "M7.5 4L3.5 8L7.5 12M3.5 8H20.5M16.5 12L20.5 16L16.5 20M20.5 16H3.5";
    case Icon::Text:
        return "M14 2.5H7C5.9 2.5 5 3.4 5 4.5V19.5C5 20.6 5.9 21.5 7 21.5H17"
               "C18.1 21.5 19 20.6 19 19.5V7.5ZM14 2.5V7.5H19M8.5 12.5H15.5M8.5 16.5H13";
    case Icon::Shelf:
        return "M3 13H8L10 16H14L16 13H21M5.8 5H18.2C18.8 5 19.3 5.3 19.6 5.9L21 13V17C21 18.1 "
               "20.1 19 19 19"
               "H5C3.9 19 3 18.1 3 17V13L4.4 5.9C4.7 5.3 5.2 5 5.8 5Z";
    case Icon::Terminal:
        return "R3 4 18 16 2M7 9L10 12L7 15M12.5 15.5H17";
    case Icon::Trash:
        return "M3.5 6.5H20.5M9 6.5V5C9 4.2 9.7 3.5 10.5 3.5H13.5C14.3 3.5 15 4.2 15 5V6.5"
               "M5.5 6.5L6.4 18.6C6.5 19.7 7.4 20.5 8.4 20.5H15.6C16.6 20.5 17.5 19.7 17.6 18.6"
               "L18.5 6.5M10 11V16M14 11V16";
    case Icon::Shrink:
        return "M9 4V9H4M15 4V9H20M9 20V15H4M15 20V15H20";
    case Icon::TurnLeft:
        return "M4 12C4 16.4 7.6 20 12 20C16.4 20 20 16.4 20 12C20 7.6 16.4 4 12 4"
               "C8.8 4 6 5.9 4.6 8.6M4.2 3.8V8.8H9.2";
    case Icon::TurnRight:
        return "M20 12C20 16.4 16.4 20 12 20C7.6 20 4 16.4 4 12C4 7.6 7.6 4 12 4"
               "C15.2 4 18 5.9 19.4 8.6M19.8 3.8V8.8H14.8";
    case Icon::TwoPanes:
        return "R3 4 18 16 2M12 4V20";
    case Icon::Undo:
        return "M8.5 5L4 9.5L8.5 14M4 9.5H14.5C17.5 9.5 20 11.8 20 14.7C20 17.6 17.5 20 14.5 20H11";
    case Icon::Usb:
        return "R7 9 10 12.5 2M9 9V3.5H15V9M11 6.2V6.1M13 6.2V6.1";
    case Icon::X:
        return "M6 6L18 18M18 6L6 18";
    }
    return "";
}

/// The thickness of the lines on the square of 24: thinner in large icons.
double lineWidth(double size) {
    // Large icons would look clumsy with lines that grow as fast as they do.
    if (size > 40)
        return (3.1 + (size - 40) * 0.018) * 24 / size;
    return size >= 20 ? 1.9 : 2.1;
}

QPixmap rendered(Icon icon, double size, const QColor &color, double ratio) {
    static std::map<Icon, QPainterPath> paths;
    auto path = paths.find(icon);
    if (path == paths.end())
        path = paths.emplace(icon, DrawingReader(drawing(icon)).read()).first;

    const int pixels = static_cast<int>(std::ceil(size * ratio));
    QPixmap picture(pixels, pixels);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(pixels / 24.0, pixels / 24.0);
    painter.setPen(QPen(color, lineWidth(size), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path->second);
    painter.end();
    picture.setDevicePixelRatio(pixels / size);
    return picture;
}

} // namespace

void drawIcon(QPainter &painter, const QRectF &where, Icon icon, double size, const QColor &color) {
    if (icon == Icon::None)
        return;
    using Key = std::tuple<Icon, int, QRgb, int>;
    static std::map<Key, QPixmap> cache;
    const double ratio = painter.device()->devicePixelRatio();
    const Key key(icon, qRound(size * 64), color.rgba(), qRound(ratio * 64));
    auto found = cache.find(key);
    if (found == cache.end()) {
        // Colours that fade make a new entry for every step.
        if (cache.size() > 2000)
            cache.clear();
        found = cache.emplace(key, rendered(icon, size, color, ratio)).first;
    }
    // On a whole pixel of the screen, or the lines would become blurred.
    const auto snap = [ratio](double value) { return std::round(value * ratio) / ratio; };
    painter.drawPixmap(
        QPointF(snap(where.center().x() - size / 2), snap(where.center().y() - size / 2)),
        found->second);
}

Icon iconForName(const QString &name) {
    static const QHash<QString, Icon> icons = [] {
        QHash<QString, Icon> all;
        const auto add = [&all](Icon icon, const QString &extensions) {
            for (const QString &extension : extensions.split(u' '))
                all.insert(extension, icon);
        };
        add(Icon::Image,
            u"jpg jpeg png gif webp bmp svg tif tiff heic heif avif jxl ico psd raw cr2 "
            "nef arw dng xcf"_s);
        add(Icon::Film, u"mp4 mkv mov avi webm m4v wmv mpg mpeg flv ogv 3gp ts mts m2ts vob"_s);
        add(Icon::Music, u"mp3 flac ogg opus wav m4a aac wma aiff aif mid midi oga mka"_s);
        add(Icon::Archive, u"zip tar gz tgz bz2 xz zst 7z rar lz lz4 cab iso dmg deb rpm jar apk "
                           "appimage"_s);
        add(Icon::Pdf, u"pdf"_s);
        add(Icon::Sheet, u"csv tsv xls xlsx ods numbers"_s);
        add(Icon::Text,
            u"txt md markdown rst log rtf doc docx odt pages epub tex srt nfo ini conf cfg"_s);
        add(Icon::Code,
            u"c h cc cpp hpp cxx rs go py js mjs ts tsx jsx java kt swift rb php pl lua sh "
            "bash fish zsh ps1 html htm css scss less xml json yaml yml toml sql vue qml cs "
            "m mm asm s zig hs ml ex exs erl clj r jl dart cmake make mk gradle diff patch"_s);
        return all;
    }();
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? icons.value(name.sliced(dot + 1).toLower(), Icon::Document) : Icon::Document;
}
