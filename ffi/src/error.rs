use std::ffi::c_char;
use std::io;
use std::mem::{offset_of, size_of};

use nc_core::archive::Trouble;

/// Why a folder could not be opened. The numbers are part of the header.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum NcErrorCode {
    /// No error.
    Ok = 0,
    /// There is nothing at this path.
    NotFound = 1,
    /// The folder may not be read.
    PermissionDenied = 2,
    /// The path leads to something that is not a folder.
    NotAFolder = 3,
    /// The path is missing or impossible.
    InvalidArgument = 4,
    /// The library failed; this is a bug.
    Internal = 5,
    /// Any other error of the system.
    Other = 6,
    /// An archive needs a password.
    Locked = 7,
    /// This is not the password.
    WrongPassword = 8,
    /// The file is larger than the caller wants.
    TooLarge = 9,
    /// The caller has ended it.
    Stopped = 10,
    /// The file is no text in UTF-8.
    NotText = 11,
    /// Somebody else has changed the file.
    Changed = 12,
    /// A document that is damaged or something else.
    Damaged = 13,
    /// A program that is needed is not installed.
    Missing = 14,
    /// There is no text, only pictures.
    NoText = 15,
}

const MESSAGE_SIZE: usize = 248;

/// An error with a text of its own, so that nobody has to free anything.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct NcError {
    /// An [`NcErrorCode`].
    pub code: u32,
    /// The error number of the system, or 0.
    pub os_code: i32,
    /// UTF-8 with a zero byte at the end.
    pub message: [c_char; MESSAGE_SIZE],
}

const _: () = {
    assert!(size_of::<NcError>() == 256);
    assert!(offset_of!(NcError, message) == 8);
};

impl NcError {
    pub(crate) fn none() -> Self {
        Self::new(NcErrorCode::Ok, 0, "")
    }

    pub(crate) fn internal() -> Self {
        Self::new(NcErrorCode::Internal, 0, "internal error")
    }

    /// A command was refused, and nothing has happened.
    pub(crate) fn refused(reason: &str) -> Self {
        Self::new(NcErrorCode::InvalidArgument, 0, reason)
    }

    pub(crate) fn new(code: NcErrorCode, os_code: i32, text: &str) -> Self {
        let mut length = text.len().min(MESSAGE_SIZE - 1);
        while !text.is_char_boundary(length) {
            length -= 1;
        }
        let mut message = [0; MESSAGE_SIZE];
        for (to, &from) in message.iter_mut().zip(&text.as_bytes()[..length]) {
            *to = from as c_char;
        }
        Self {
            code: code as u32,
            os_code,
            message,
        }
    }
}

impl From<&Trouble> for NcError {
    fn from(trouble: &Trouble) -> Self {
        let code = match trouble {
            Trouble::Locked => NcErrorCode::Locked,
            Trouble::WrongPassword => NcErrorCode::WrongPassword,
            Trouble::TooLarge => NcErrorCode::TooLarge,
            Trouble::Stopped => NcErrorCode::Stopped,
            Trouble::Missing | Trouble::System(io::ErrorKind::NotFound, _) => NcErrorCode::NotFound,
            Trouble::System(io::ErrorKind::PermissionDenied, _) => NcErrorCode::PermissionDenied,
            _ => NcErrorCode::Other,
        };
        Self::new(code, 0, &trouble.to_string())
    }
}

impl From<&io::Error> for NcError {
    fn from(error: &io::Error) -> Self {
        let trouble = error
            .get_ref()
            .and_then(|inner| inner.downcast_ref::<Trouble>());
        if let Some(trouble) = trouble {
            return trouble.into();
        }
        let code = match error.kind() {
            io::ErrorKind::NotFound => NcErrorCode::NotFound,
            io::ErrorKind::PermissionDenied => NcErrorCode::PermissionDenied,
            io::ErrorKind::NotADirectory => NcErrorCode::NotAFolder,
            io::ErrorKind::InvalidInput => NcErrorCode::InvalidArgument,
            _ => NcErrorCode::Other,
        };
        Self::new(code, error.raw_os_error().unwrap_or(0), &error.to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_long_message_is_cut_between_two_characters() {
        let error = NcError::new(NcErrorCode::Other, 0, &"ї".repeat(200));
        let bytes: Vec<u8> = error
            .message
            .iter()
            .take_while(|&&c| c != 0)
            .map(|&c| c as u8)
            .collect();
        assert_eq!(bytes.len(), 246);
        assert_eq!(String::from_utf8(bytes).unwrap(), "ї".repeat(123));
    }
}
