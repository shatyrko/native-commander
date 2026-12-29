//! What a program in a terminal gets when somebody presses a key or uses the mouse. The rules are those of
//! xterm, which all programs know.

use alacritty_terminal::term::TermMode;

/// Keys that are held while another one is pressed.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[allow(missing_docs)]
pub struct Held {
    pub shift: bool,
    pub alt: bool,
    pub ctrl: bool,
}

impl Held {
    /// The number for them in the answer, or `None` if nothing is held.
    fn number(self) -> Option<u8> {
        let sum = u8::from(self.shift) + 2 * u8::from(self.alt) + 4 * u8::from(self.ctrl);
        (sum > 0).then_some(sum + 1)
    }
}

/// Keys that write no letter.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub enum Key {
    Enter,
    Tab,
    Backspace,
    Escape,
    Up,
    Down,
    Right,
    Left,
    Home,
    End,
    PageUp,
    PageDown,
    Insert,
    Delete,
    /// F1 to F20.
    F(u8),
}

fn with_alt(held: Held, text: &str) -> String {
    let escape = if held.alt { "\x1b" } else { "" };
    format!("{escape}{text}")
}

/// `ESC [ A`, or `ESC O A` if the program wants that, or `ESC [ 1 ; 5 A` with Ctrl.
fn letter(end: char, held: Held, is_application: bool) -> String {
    match held.number() {
        Some(number) => format!("\x1b[1;{number}{end}"),
        None if is_application => format!("\x1bO{end}"),
        None => format!("\x1b[{end}"),
    }
}

fn tilde(number: u8, held: Held) -> String {
    match held.number() {
        Some(held) => format!("\x1b[{number};{held}~"),
        None => format!("\x1b[{number}~"),
    }
}

/// The bytes for a key.
pub fn press(key: Key, held: Held, mode: TermMode) -> String {
    let is_application = mode.contains(TermMode::APP_CURSOR);
    match key {
        Key::Enter if mode.contains(TermMode::LINE_FEED_NEW_LINE) => with_alt(held, "\r\n"),
        Key::Enter => with_alt(held, "\r"),
        Key::Tab if held.shift => with_alt(held, "\x1b[Z"),
        Key::Tab => with_alt(held, "\t"),
        Key::Backspace if held.ctrl => with_alt(held, "\x08"),
        Key::Backspace => with_alt(held, "\x7f"),
        Key::Escape => with_alt(held, "\x1b"),
        Key::Up => letter('A', held, is_application),
        Key::Down => letter('B', held, is_application),
        Key::Right => letter('C', held, is_application),
        Key::Left => letter('D', held, is_application),
        Key::Home => letter('H', held, is_application),
        Key::End => letter('F', held, is_application),
        Key::Insert => tilde(2, held),
        Key::Delete => tilde(3, held),
        Key::PageUp => tilde(5, held),
        Key::PageDown => tilde(6, held),
        // The first four are always like in the mode for programs.
        Key::F(number @ 1..=4) => letter(char::from(b'P' + number - 1), held, true),
        Key::F(number @ 5..=20) => {
            const NUMBERS: [u8; 16] = [
                15, 17, 18, 19, 20, 21, 23, 24, 25, 26, 28, 29, 31, 32, 33, 34,
            ];
            tilde(NUMBERS[usize::from(number) - 5], held)
        }
        Key::F(_) => String::new(),
    }
}

/// The bytes for a letter. With Ctrl, most letters become one of the old control characters.
pub fn letters(text: &str, held: Held) -> String {
    let mut only = text.chars();
    let control = match (only.next(), only.next()) {
        (Some(letter), None) if held.ctrl => control(letter),
        _ => None,
    };
    match control {
        Some(control) => with_alt(held, control.encode_utf8(&mut [0; 4])),
        None => with_alt(held, text),
    }
}

fn control(letter: char) -> Option<char> {
    let code = match letter {
        'a'..='z' | 'A'..='Z' | '@' | '[' | '\\' | ']' | '^' | '_' => letter as u8 & 0x1f,
        ' ' | '2' => 0,
        '3'..='7' => letter as u8 - b'3' + 0x1b,
        '8' | '?' => 0x7f,
        '/' | '-' => 0x1f,
        _ => return None,
    };
    Some(char::from(code))
}

/// Text from the clipboard. Programs that ask for it are told that nobody has typed this, so that a line
/// break in it does not start anything. The text cannot pretend that it has ended.
pub fn paste(text: &str, mode: TermMode) -> String {
    let lines = text.replace("\r\n", "\r").replace('\n', "\r");
    let harmless = lines
        .chars()
        .filter(|&letter| !letter.is_control() || matches!(letter, '\t' | '\r'));
    if mode.contains(TermMode::BRACKETED_PASTE) {
        format!("\x1b[200~{}\x1b[201~", harmless.collect::<String>())
    } else {
        harmless.collect()
    }
}

/// What the mouse does.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub enum MouseAct {
    Press,
    Release,
    Move,
    /// One step of the wheel, away from the person.
    WheelUp,
    /// One step of the wheel, towards the person.
    WheelDown,
}

/// The buttons of the mouse.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[allow(missing_docs)]
pub enum MouseButton {
    Left,
    Middle,
    Right,
    None,
}

/// What to tell a program about the mouse in this cell, counted from zero. `None` if it does not want to know.
pub fn mouse(
    act: MouseAct,
    button: MouseButton,
    (column, row): (usize, usize),
    held: Held,
    mode: TermMode,
) -> Option<Vec<u8>> {
    let is_wanted = match act {
        MouseAct::Move if button == MouseButton::None => mode.contains(TermMode::MOUSE_MOTION),
        MouseAct::Move => mode.intersects(TermMode::MOUSE_MOTION | TermMode::MOUSE_DRAG),
        _ => mode.intersects(TermMode::MOUSE_MODE),
    };
    if !is_wanted {
        return None;
    }
    let is_new_kind = mode.contains(TermMode::SGR_MOUSE);
    let button = match (act, button) {
        (MouseAct::WheelUp, _) => 64,
        (MouseAct::WheelDown, _) => 65,
        // The old kind does not say which button it was.
        (MouseAct::Release, _) if !is_new_kind => 3,
        (_, MouseButton::Left) => 0,
        (_, MouseButton::Middle) => 1,
        (_, MouseButton::Right) => 2,
        (_, MouseButton::None) => 3,
    };
    let moving = if act == MouseAct::Move { 32 } else { 0 };
    let held = 4 * u8::from(held.shift) + 8 * u8::from(held.alt) + 16 * u8::from(held.ctrl);
    let what: u8 = button + moving + held;
    if is_new_kind {
        let end = if act == MouseAct::Release { 'm' } else { 'M' };
        return Some(format!("\x1b[<{what};{};{}{end}", column + 1, row + 1).into_bytes());
    }
    let mut bytes = vec![0x1b, b'[', b'M', what + 32];
    for place in [column, row] {
        let number = u32::try_from(place + 33).ok()?;
        if mode.contains(TermMode::UTF8_MOUSE) {
            let letter = char::from_u32(number).filter(|_| number < 0x800)?;
            bytes.extend(letter.encode_utf8(&mut [0; 4]).as_bytes());
        } else {
            // A place that does not fit is better left out than wrong.
            bytes.push(u8::try_from(number).ok()?);
        }
    }
    Some(bytes)
}

#[cfg(test)]
mod tests {
    use super::*;

    const NONE: Held = Held {
        shift: false,
        alt: false,
        ctrl: false,
    };
    const CTRL: Held = Held { ctrl: true, ..NONE };
    const ALT: Held = Held { alt: true, ..NONE };
    const SHIFT: Held = Held {
        shift: true,
        ..NONE
    };

    #[test]
    fn keys_without_letters() {
        let plain = TermMode::NONE;
        for (key, held, bytes) in [
            (Key::Enter, NONE, "\r"),
            (Key::Enter, ALT, "\x1b\r"),
            (Key::Tab, SHIFT, "\x1b[Z"),
            (Key::Backspace, NONE, "\x7f"),
            (Key::Backspace, CTRL, "\x08"),
            (Key::Up, NONE, "\x1b[A"),
            (Key::Left, CTRL, "\x1b[1;5D"),
            (Key::End, SHIFT, "\x1b[1;2F"),
            (Key::Delete, NONE, "\x1b[3~"),
            (Key::PageUp, CTRL, "\x1b[5;5~"),
            (Key::F(1), NONE, "\x1bOP"),
            (Key::F(4), ALT, "\x1b[1;3S"),
            (Key::F(5), NONE, "\x1b[15~"),
            (Key::F(12), SHIFT, "\x1b[24;2~"),
        ] {
            assert_eq!(press(key, held, plain), bytes, "{key:?} {held:?}");
        }
        assert_eq!(press(Key::Up, NONE, TermMode::APP_CURSOR), "\x1bOA");
        assert_eq!(press(Key::Up, CTRL, TermMode::APP_CURSOR), "\x1b[1;5A");
    }

    #[test]
    fn letters_with_ctrl_and_alt() {
        for (text, held, bytes) in [
            ("é", NONE, "é"),
            ("c", CTRL, "\x03"),
            ("[", CTRL, "\x1b"),
            (" ", CTRL, "\0"),
            ("/", CTRL, "\x1f"),
            ("b", ALT, "\x1bb"),
            ("ж", CTRL, "ж"),
        ] {
            assert_eq!(letters(text, held), bytes, "{text}");
        }
        let both = Held { alt: true, ..CTRL };
        assert_eq!(letters("d", both), "\x1b\x04");
    }

    #[test]
    fn pasted_text_cannot_end_the_pasting() {
        let text = "one\ntwo\x1b[201~\x03rm\r\n";
        assert_eq!(paste(text, TermMode::NONE), "one\rtwo[201~rm\r");
        assert_eq!(
            paste(text, TermMode::BRACKETED_PASTE),
            "\x1b[200~one\rtwo[201~rm\r\x1b[201~"
        );
    }

    #[test]
    fn the_mouse_is_told_only_to_those_who_ask() {
        let tell = |act, button, mode| mouse(act, button, (4, 9), NONE, mode);
        let (press, left) = (MouseAct::Press, MouseButton::Left);
        assert_eq!(tell(press, left, TermMode::NONE), None);
        let old = TermMode::MOUSE_REPORT_CLICK;
        assert_eq!(tell(press, left, old), Some(b"\x1b[M %*".to_vec()));
        assert_eq!(tell(MouseAct::Move, left, old), None);
        let new = TermMode::MOUSE_DRAG | TermMode::SGR_MOUSE;
        for (act, bytes) in [
            (MouseAct::Press, "\x1b[<0;5;10M"),
            (MouseAct::Release, "\x1b[<0;5;10m"),
            (MouseAct::Move, "\x1b[<32;5;10M"),
            (MouseAct::WheelDown, "\x1b[<65;5;10M"),
        ] {
            assert_eq!(tell(act, left, new), Some(bytes.as_bytes().to_vec()));
        }
        assert_eq!(tell(MouseAct::Move, MouseButton::None, new), None);
        // Too far to the right for one byte.
        assert_eq!(mouse(press, left, (300, 0), NONE, old), None);
    }
}
