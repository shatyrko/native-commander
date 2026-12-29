#pragma once

#include <QColor>
#include <QPainter>
#include <QPixmap>

/// The line drawings of the program. All are drawn on a square of 24 and get their colour from the
/// theme, so they stay sharp at every size and fit every theme.
enum class Icon {
    None,
    Alert,
    ArrowDown,
    ArrowLeft,
    ArrowRight,
    ArrowUp,
    Archive,
    Check,
    ChevronDown,
    ChevronRight,
    Circle,
    CheckCircle,
    Clock,
    Code,
    Columns,
    Command,
    Copy,
    Cut,
    Desktop,
    Disk,
    Document,
    Download,
    Eye,
    EyeOff,
    File,
    FilePlus,
    Film,
    Folder,
    FolderOpen,
    FolderPlus,
    Go,
    Home,
    Image,
    Grid,
    Info,
    Layout,
    Link,
    List,
    Lock,
    Menu,
    Minus,
    Move,
    Music,
    OnePane,
    Paste,
    Pause,
    Pdf,
    Pencil,
    Places,
    Play,
    Plus,
    Preview,
    Redo,
    Refresh,
    Rename,
    Search,
    Sheet,
    Shelf,
    Sliders,
    Star,
    Swap,
    Terminal,
    Text,
    Trash,
    TwoPanes,
    Undo,
    Usb,
    X,
};

/// Draws the icon in the middle of the rectangle; `size` is its side.
void drawIcon(QPainter &painter, const QRectF &where, Icon icon, double size, const QColor &color);

/// The icon for a file of this name, and for folders and links.
Icon iconForName(const QString &name);
