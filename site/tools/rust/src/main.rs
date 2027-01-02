//! Relembra's measured commands in Rust: `note`, `find`, `wake`, `check` and `mcp`.
//!
//! It exists so that the website can compare languages on the same work and the same store.
//! It reads one scope, from `RELEMBRA_SCOPE`, and never creates or migrates a store.

mod error;
mod mcp;
mod store;
mod text;

use std::io::{self, Write};
use std::path::PathBuf;
use std::process::ExitCode;
use std::{env, fmt};

use error::{Error, Result};
use store::{Draft, Store, Writer};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
const DEFAULT_LIMIT: usize = 10;
const MAX_LIMIT: usize = 100;
const DEFAULT_BUDGET: usize = 9500;
const MAX_BUDGET: usize = 1_000_000;
const MAX_QUERY_LENGTH: usize = 1000;
const MAX_SCOPE_BYTES: usize = 256;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Format {
    Plain,
    Json,
}

/// The command line after the command's name.
#[derive(Debug, Default)]
struct Args {
    words: Vec<String>,
    pinned: bool,
    limit: Option<usize>,
    budget: Option<usize>,
    op_id: Option<String>,
}

impl Args {
    fn parse(command: &str, mut args: impl Iterator<Item = String>) -> Result<Self> {
        let mut out = Self::default();
        let mut flags = true;
        while let Some(arg) = args.next() {
            if !flags || !arg.starts_with('-') {
                out.words.push(arg);
                continue;
            }
            let mut value = || args.next().ok_or(Error::Usage("missing-value"));
            match (command, arg.as_str()) {
                (_, "--") => flags = false,
                (_, "--json") => {}
                ("note", "--pin") => out.pinned = true,
                ("note", "--op-id") => out.op_id = Some(value()?),
                ("find", "--limit") => out.limit = Some(number(&value()?, MAX_LIMIT)?),
                ("wake", "--budget") => out.budget = Some(number(&value()?, MAX_BUDGET)?),
                _ => return Err(Error::Usage("unknown-flag")),
            }
        }
        let (least, most) = match command {
            "note" => (1, 1),
            "find" => (1, usize::MAX),
            _ => (0, 0),
        };
        if out.words.len() > most {
            return Err(Error::Usage("extra-argument"));
        }
        if out.words.len() < least {
            return Err(Error::Usage("missing-argument"));
        }
        Ok(out)
    }
}

fn number(value: &str, max: usize) -> Result<usize> {
    match value.parse() {
        Ok(n) if (1..=max).contains(&n) => Ok(n),
        _ => Err(Error::Usage("bad-value")),
    }
}

/// A non-empty environment variable.
fn var(name: &str) -> Option<String> {
    env::var(name).ok().filter(|v| !v.is_empty())
}

fn store_path() -> Result<PathBuf> {
    let home = match env::var_os("RELEMBRA_HOME").filter(|v| !v.is_empty()) {
        Some(dir) => PathBuf::from(dir),
        None => {
            PathBuf::from(env::var_os("HOME").ok_or(Error::Scope("no-home"))?).join(".relembra")
        }
    };
    Ok(home.join("relembra.db"))
}

fn scope() -> Result<String> {
    let scope = var("RELEMBRA_SCOPE").ok_or(Error::Scope("unset"))?;
    match text::violation(&scope, MAX_SCOPE_BYTES) {
        Some(rule) => Err(Error::Scope(rule)),
        None => Ok(scope),
    }
}

fn writer(harness: &str) -> Writer {
    let or = |name: &str, default: &str| var(name).unwrap_or_else(|| default.to_owned());
    Writer {
        agent: or("RELEMBRA_AGENT", "unknown"),
        harness: or("RELEMBRA_HARNESS", harness),
        model: or("RELEMBRA_MODEL", "unknown"),
        host: rustix::system::uname().nodename().to_string_lossy().into_owned(),
    }
}

fn run(command: &str, args: impl Iterator<Item = String>, format: Format) -> Result<()> {
    if !matches!(command, "--version" | "note" | "find" | "wake" | "check" | "mcp") {
        return Err(Error::Usage("unknown-command"));
    }
    let args = Args::parse(command, args)?;
    if command == "--version" {
        return match format {
            Format::Plain => print(format_args!("relembra {VERSION}")),
            Format::Json => print_data(&format!("{{\"version\":\"{VERSION}\"}}")),
        };
    }
    let (path, scope) = (store_path()?, scope()?);
    match command {
        "note" => {
            let text = args.words[0].as_str();
            // Refuse the text before opening the store.
            if let Some(rule) = text::violation(text, store::MAX_MEMORY_BYTES) {
                return Err(Error::Guard(rule));
            }
            let op_id = match args.op_id {
                Some(id) => id,
                None => format!("cli-{}", store::uuid_v4()?),
            };
            let draft = Draft { text, pinned: args.pinned, trust: "agent", source: None, op_id };
            let memory = Store::open(&path, &scope)?.note(&draft, &writer("cli"))?;
            if format == Format::Plain {
                return print(format_args!("{}", memory.id));
            }
            let mut out = String::from("{\"memory\":");
            memory.push_json(&mut out);
            out.push('}');
            print_data(&out)
        }
        "find" => find(&Store::open_to_read(&path, &scope)?, &args, format),
        "wake" => {
            let store = Store::open_to_read(&path, &scope)?;
            let block = store.wake(args.budget.unwrap_or(DEFAULT_BUDGET))?;
            if format == Format::Plain {
                return print(format_args!("{}", block.text));
            }
            let mut out = String::from("{\"text\":");
            text::push_json(&mut out, &block.text);
            out.push_str(",\"memoryIds\":[");
            for (i, id) in block.ids.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                text::push_json(&mut out, id);
            }
            out.push_str("]}");
            print_data(&out)
        }
        "check" => {
            let report = Store::open_to_read(&path, &scope)?.check()?;
            let mut out = String::from("{\"scope\":");
            text::push_json(&mut out, &scope);
            out.push_str(",\"store\":");
            text::push_json(&mut out, &path.to_string_lossy());
            text::push_fmt(
                &mut out,
                format_args!(
                    ",\"integrity\":\"ok\",\"schemaVersion\":{},\"events\":{},\"memories\":{},\
                     \"erasurePending\":{{\"work\":{},\"carriers\":{}}},\"walScrubPending\":{}}}",
                    report.schema_version,
                    report.events,
                    report.memories,
                    report.erasure_work,
                    report.erasure_carriers,
                    report.scrub_pending
                ),
            );
            print_data(&out)
        }
        _ => mcp::serve(Store::open(&path, &scope)?, writer("mcp"), scope),
    }
}

fn find(store: &Store, args: &Args, format: Format) -> Result<()> {
    let query = args.words.join(" ");
    if query.encode_utf16().count() > MAX_QUERY_LENGTH {
        return Err(Error::Usage("bad-value"));
    }
    let found = store.find(&query, args.limit.unwrap_or(DEFAULT_LIMIT))?;
    let mut out = String::new();
    if format == Format::Json {
        out.push_str("{\"results\":[");
        for (i, hit) in found.hits.iter().enumerate() {
            out.push_str(if i == 0 { "{\"memory\":" } else { ",{\"memory\":" });
            hit.memory.push_json(&mut out);
            out.push_str(",\"score\":");
            text::push_score(&mut out, hit.score);
            out.push('}');
        }
        out.push_str(if found.no_terms { "],\"emptyQueryTerms\":true}" } else { "]}" });
        return print_data(&out);
    }
    if found.no_terms {
        return print(format_args!(
            "notice: query yielded no searchable terms (distinct from 0 matching memories)"
        ));
    }
    for hit in &found.hits {
        hit.memory.push_xml(&mut out);
        out.push('\n');
    }
    io::stdout().write_all(out.as_bytes())?;
    Ok(())
}

fn print(args: fmt::Arguments<'_>) -> Result<()> {
    Ok(io::stdout().write_all(format!("{args}\n").as_bytes())?)
}

fn print_data(data: &str) -> Result<()> {
    print(format_args!("{{\"ok\":true,\"data\":{data}}}"))
}

fn main() -> ExitCode {
    let args: Vec<String> = match env::args_os().skip(1).map(|a| a.into_string()).collect() {
        Ok(args) => args,
        Err(_) => {
            eprintln!("relembra: arguments must be UTF-8");
            return ExitCode::from(2);
        }
    };
    let json = args.iter().take_while(|a| *a != "--").any(|a| a == "--json");
    let format = if json { Format::Json } else { Format::Plain };
    // `--json` may come before the command.
    let mut rest = args.into_iter().skip_while(|a| a == "--json");
    let command = rest.next().unwrap_or_default();
    let Err(e) = run(&command, rest, format) else { return ExitCode::SUCCESS };
    if format == Format::Json {
        let mut out = format!("{{\"ok\":false,\"error\":{{\"code\":\"{}\"", e.code());
        if let Some(rule) = e.rule() {
            out.push_str(",\"rule\":");
            text::push_json(&mut out, rule);
        }
        out.push_str("}}\n");
        // Nothing is left to report to if standard output is gone.
        let _ = io::stdout().write_all(out.as_bytes());
    } else {
        eprintln!("relembra: {e}");
    }
    ExitCode::from(e.exit())
}
