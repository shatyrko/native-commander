//! Lines and blocks that have to touch those of the next cell.
//!
//! Programs draw frames, bars and pictures with these characters. The glyph of a font is seldom exactly as
//! large as a cell, which leaves gaps. So a window draws these itself.

/// A rectangle in eighths of a cell: left, top, right, bottom.
pub type Block = [u8; 4];

/// What a character looks like.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Shape {
    /// Lines from the middle of the cell to its edges.
    Lines {
        /// To the top, the right, the bottom and the left: 0 is none, 1 thin, 2 thick, 3 double.
        arms: [u8; 4],
        /// The two lines meet in a curve.
        is_round: bool,
    },
    /// Up to two filled rectangles. An empty one does not count.
    Blocks([Block; 2]),
    /// The whole cell, in this many quarters of the colour.
    Shade(u8),
}

/// The lines of U+2500 to U+257F, two bits for each arm, the top one lowest. Zero is left to the font: dashes
/// and slanted lines.
const LINES: [u8; 128] = [
    0x44, 0x88, 0x11, 0x22, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x18, 0x24, 0x28,
    0x50, 0x90, 0x60, 0xa0, 0x05, 0x09, 0x06, 0x0a, 0x41, 0x81, 0x42, 0x82, 0x15, 0x19, 0x16, 0x25,
    0x26, 0x1a, 0x29, 0x2a, 0x51, 0x91, 0x52, 0x61, 0x62, 0x92, 0xa1, 0xa2, 0x54, 0x94, 0x58, 0x98,
    0x64, 0xa4, 0x68, 0xa8, 0x45, 0x85, 0x49, 0x89, 0x46, 0x86, 0x4a, 0x8a, 0x55, 0x95, 0x59, 0x99,
    0x56, 0x65, 0x66, 0x96, 0x5a, 0xa5, 0x69, 0x9a, 0xa9, 0xa6, 0x6a, 0xaa, 0x00, 0x00, 0x00, 0x00,
    0xcc, 0x33, 0x1c, 0x34, 0x3c, 0xd0, 0x70, 0xf0, 0x0d, 0x07, 0x0f, 0xc1, 0x43, 0xc3, 0x1d, 0x37,
    0x3f, 0xd1, 0x73, 0xf3, 0xdc, 0x74, 0xfc, 0xcd, 0x47, 0xcf, 0xdd, 0x77, 0xff, 0x14, 0x50, 0x41,
    0x05, 0x00, 0x00, 0x00, 0x40, 0x01, 0x04, 0x10, 0x80, 0x02, 0x08, 0x20, 0x48, 0x21, 0x84, 0x12,
];

const NOTHING: Block = [0; 4];
const TOP_LEFT: Block = [0, 0, 4, 4];
const TOP_RIGHT: Block = [4, 0, 8, 4];
const BOTTOM_LEFT: Block = [0, 4, 4, 8];
const BOTTOM_RIGHT: Block = [4, 4, 8, 8];
const LEFT: Block = [0, 0, 4, 8];
const RIGHT: Block = [4, 0, 8, 8];

/// How to draw this character. `None` for everything that the font does well.
pub fn shape(text: char) -> Option<Shape> {
    let code = u32::from(text);
    let one = |block| Some(Shape::Blocks([block, NOTHING]));
    let two = |first, second| Some(Shape::Blocks([first, second]));
    // All numbers below are at most 8.
    let eighths = |from: u32| u8::try_from(code.abs_diff(from)).unwrap_or(0);
    match code {
        0x2500..=0x257F => {
            let bits = LINES[(code - 0x2500) as usize];
            let arm = |index: u8| (bits >> (2 * index)) & 3;
            (bits != 0).then(|| Shape::Lines {
                arms: [arm(0), arm(1), arm(2), arm(3)],
                is_round: (0x256D..=0x2570).contains(&code),
            })
        }
        0x2580 => one([0, 0, 8, 4]),
        // From below, one eighth more each time, up to the full block.
        0x2581..=0x2588 => one([0, 8 - eighths(0x2580), 8, 8]),
        // From the left, one eighth less each time.
        0x2589..=0x258F => one([0, 0, eighths(0x2590), 8]),
        0x2590 => one(RIGHT),
        0x2591..=0x2593 => Some(Shape::Shade(eighths(0x2590))),
        0x2594 => one([0, 0, 8, 1]),
        0x2595 => one([7, 0, 8, 8]),
        0x2596 => one(BOTTOM_LEFT),
        0x2597 => one(BOTTOM_RIGHT),
        0x2598 => one(TOP_LEFT),
        0x2599 => two(LEFT, BOTTOM_RIGHT),
        0x259A => two(TOP_LEFT, BOTTOM_RIGHT),
        0x259B => two(LEFT, TOP_RIGHT),
        0x259C => two(TOP_LEFT, RIGHT),
        0x259D => one(TOP_RIGHT),
        0x259E => two(TOP_RIGHT, BOTTOM_LEFT),
        0x259F => two(RIGHT, BOTTOM_LEFT),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn arms(text: char) -> [u8; 4] {
        match shape(text) {
            Some(Shape::Lines { arms, .. }) => arms,
            other => panic!("{text}: {other:?}"),
        }
    }

    #[test]
    fn lines_lead_where_the_character_shows() {
        assert_eq!(arms('─'), [0, 1, 0, 1]);
        assert_eq!(arms('┃'), [2, 0, 2, 0]);
        assert_eq!(arms('┌'), [0, 1, 1, 0]);
        assert_eq!(arms('╬'), [3, 3, 3, 3]);
        assert_eq!(arms('╟'), [3, 1, 3, 0]);
        assert_eq!(arms('┽'), [1, 1, 1, 2]);
        assert_eq!(arms('╼'), [0, 2, 0, 1]);
        let is_round = |text| matches!(shape(text), Some(Shape::Lines { is_round: true, .. }));
        assert!("╭╮╯╰".chars().all(is_round));
        assert!(!"┌┐┘└".chars().any(is_round));
    }

    #[test]
    fn blocks_grow_from_their_side() {
        let first = |text| match shape(text) {
            Some(Shape::Blocks([first, NOTHING])) => first,
            other => panic!("{text}: {other:?}"),
        };
        assert_eq!(first('▁'), [0, 7, 8, 8]);
        assert_eq!(first('▇'), [0, 1, 8, 8]);
        assert_eq!(first('█'), [0, 0, 8, 8]);
        assert_eq!(first('▉'), [0, 0, 7, 8]);
        assert_eq!(first('▏'), [0, 0, 1, 8]);
        assert_eq!(first('▀'), [0, 0, 8, 4]);
        assert_eq!(shape('▓'), Some(Shape::Shade(3)));
        assert_eq!(
            shape('▚'),
            Some(Shape::Blocks([[0, 0, 4, 4], [4, 4, 8, 8]]))
        );
        // Three quarters of the cell, without counting any part of it twice.
        for text in "▙▛▜▟".chars() {
            let Some(Shape::Blocks(blocks)) = shape(text) else {
                panic!("{text}");
            };
            let area = |block: Block| (block[2] - block[0]) * (block[3] - block[1]);
            assert_eq!(area(blocks[0]) + area(blocks[1]), 48, "{text}");
        }
    }

    #[test]
    fn letters_dashes_and_slanted_lines_are_left_to_the_font() {
        assert!("a ┄╱╳→█".chars().take(6).all(|text| shape(text).is_none()));
    }
}
