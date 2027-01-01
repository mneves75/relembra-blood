//! Every way a command can fail, with the codes and exit statuses of the released CLI.

use std::{fmt, io};

/// A failed command.
#[derive(Debug)]
pub enum Error {
    /// The command line is wrong. The rule names how.
    Usage(&'static str),
    /// The text may not be stored. The rule names why.
    Guard(&'static str),
    /// A label of the writer may not be stored.
    Provenance(String),
    /// `RELEMBRA_SCOPE` or `RELEMBRA_HOME` is missing or not usable.
    Scope(&'static str),
    /// There is no store at the configured path.
    NoStore,
    /// The store's file or directory is not private to this user.
    StoreFile(&'static str),
    /// The operation id was already used for something else.
    OpConflict,
    /// A memory was erased while the answer was being written.
    Redacted,
    /// The budget cannot hold even an empty answer.
    Budget,
    /// The store contradicts itself.
    Integrity,
    /// SQLite refused or failed.
    Sqlite(rusqlite::Error),
    /// The operating system refused or failed.
    Io(io::Error),
}

pub type Result<T> = std::result::Result<T, Error>;

impl Error {
    pub fn code(&self) -> &'static str {
        match self {
            Self::Usage(_) => "usage",
            Self::Guard(_) => "guard",
            Self::Provenance(_) => "provenance",
            Self::Scope(_) => "no-scope",
            Self::NoStore => "no-store",
            Self::StoreFile(_) => "store-file",
            Self::OpConflict => "op-conflict",
            Self::Redacted => "redacted",
            Self::Budget => "budget",
            Self::Integrity => "integrity",
            Self::Sqlite(e) if e.sqlite_error_code() == Some(rusqlite::ErrorCode::DatabaseBusy) => {
                "store-busy"
            }
            Self::Sqlite(_) | Self::Io(_) => "store",
        }
    }

    pub fn rule(&self) -> Option<&str> {
        match self {
            Self::Usage(rule) | Self::Guard(rule) | Self::Scope(rule) | Self::StoreFile(rule) => {
                Some(rule)
            }
            Self::Provenance(rule) => Some(rule),
            _ => None,
        }
    }

    pub fn exit(&self) -> u8 {
        match self {
            Self::Usage(_) | Self::Scope(_) => 2,
            Self::Guard(_)
            | Self::Provenance(_)
            | Self::OpConflict
            | Self::Redacted
            | Self::Budget => 1,
            _ => 3,
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.code())?;
        if let Some(rule) = self.rule() {
            write!(f, " ({rule})")?;
        }
        match self {
            Self::Sqlite(e) => write!(f, ": {e}"),
            Self::Io(e) => write!(f, ": {e}"),
            _ => Ok(()),
        }
    }
}

impl std::error::Error for Error {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            Self::Sqlite(e) => Some(e),
            Self::Io(e) => Some(e),
            _ => None,
        }
    }
}

impl From<rusqlite::Error> for Error {
    fn from(e: rusqlite::Error) -> Self {
        Self::Sqlite(e)
    }
}

impl From<io::Error> for Error {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}
