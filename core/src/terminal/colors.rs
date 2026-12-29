//! From the colours that a program names to those on the screen.

use alacritty_terminal::term::cell::{Cell, Flags};
use alacritty_terminal::term::color;
use alacritty_terminal::vte::ansi::{Color, NamedColor, Rgb};

/// A colour as `0xRRGGBB`.
pub type Paint = u32;

/// The colours of the theme.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Palette {
    /// Black, red, green, yellow, blue, magenta, cyan and white, then the same in bright.
    pub named: [Paint; 16],
    /// Text without a colour of its own.
    pub foreground: Paint,
    /// Behind everything.
    pub background: Paint,
    /// The cursor.
    pub cursor: Paint,
}

pub fn to_rgb(paint: Paint) -> Rgb {
    let [_, r, g, b] = paint.to_be_bytes();
    Rgb { r, g, b }
}

fn from_rgb(color: Rgb) -> Paint {
    u32::from_be_bytes([0, color.r, color.g, color.b])
}

/// A third of the way from `paint` to `other`.
fn dimmed(paint: Paint, other: Paint) -> Paint {
    let (from, to) = (paint.to_be_bytes(), other.to_be_bytes());
    let mix = |index: usize| {
        let mixed = (u16::from(from[index]) * 2 + u16::from(to[index])) / 3;
        u8::try_from(mixed).unwrap_or(u8::MAX)
    };
    u32::from_be_bytes([0, mix(1), mix(2), mix(3)])
}

impl Palette {
    /// The colour with this number, unless a program has changed it: 0 to 15 are named, 16 to 231 a cube, 232
    /// to 255 gray, and the rest is what [`NamedColor`] says.
    pub fn numbered(&self, number: usize) -> Paint {
        let byte = |value: usize| u32::try_from(value).unwrap_or(0) & 0xFF;
        match number {
            0..16 => self.named[number],
            16..232 => {
                let step = |digit: usize| if digit == 0 { 0 } else { digit * 40 + 55 };
                let rest = number - 16;
                let parts = [rest / 36, rest / 6 % 6, rest % 6].map(|digit| byte(step(digit)));
                parts[0] << 16 | parts[1] << 8 | parts[2]
            }
            232..=255 => byte((number - 232) * 10 + 8) * 0x01_01_01,
            257 => self.background,
            258 => self.cursor,
            259..=266 => dimmed(self.named[number - 259], self.background),
            268 => dimmed(self.foreground, self.background),
            _ => self.foreground,
        }
    }

    fn find(&self, changed: &color::Colors, number: usize) -> Paint {
        changed[number].map_or_else(|| self.numbered(number), from_rgb)
    }

    fn of(&self, changed: &color::Colors, color: Color) -> Paint {
        match color {
            Color::Named(name) => self.find(changed, name as usize),
            Color::Indexed(number) => self.find(changed, usize::from(number)),
            Color::Spec(exact) => from_rgb(exact),
        }
    }

    /// The colour of the text of a cell, of what is behind it, and of the line below it. The last one says
    /// whether the background is the one of the whole terminal.
    pub fn cell(&self, changed: &color::Colors, cell: &Cell) -> (Paint, Paint, Paint, bool) {
        let mut front = self.of(changed, cell.fg);
        let mut back = self.of(changed, cell.bg);
        let mut is_plain = cell.bg == Color::Named(NamedColor::Background);
        if cell.flags.contains(Flags::DIM) {
            front = dimmed(front, back);
        }
        if cell.flags.contains(Flags::INVERSE) {
            std::mem::swap(&mut front, &mut back);
            is_plain = false;
        }
        if cell.flags.contains(Flags::HIDDEN) {
            front = back;
        }
        let line = cell
            .underline_color()
            .map_or(front, |color| self.of(changed, color));
        (front, back, line, is_plain)
    }

    /// The colour of the cursor.
    pub fn cursor(&self, changed: &color::Colors) -> Paint {
        self.find(changed, NamedColor::Cursor as usize)
    }

    /// The colour behind everything.
    pub fn background(&self, changed: &color::Colors) -> Paint {
        self.find(changed, NamedColor::Background as usize)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numbers_mean_what_every_terminal_means_by_them() {
        let mut named = [0; 16];
        named[1] = 0xCC_00_00;
        let palette = Palette {
            named,
            foreground: 0xEE_EE_EE,
            background: 0x11_11_11,
            cursor: 0xFF_FF_00,
        };
        for (number, paint) in [
            (1, 0xCC_00_00),
            (16, 0),
            (21, 0x00_00_FF),
            (110, 0x87_AF_D7),
            (196, 0xFF_00_00),
            (231, 0xFF_FF_FF),
            (232, 0x08_08_08),
            (255, 0xEE_EE_EE),
            (256, 0xEE_EE_EE),
            (257, 0x11_11_11),
            (258, 0xFF_FF_00),
        ] {
            assert_eq!(palette.numbered(number), paint, "{number}");
        }
        assert_eq!(dimmed(0xFF_00_30, 0x00_00_00), 0xAA_00_20);
    }
}
