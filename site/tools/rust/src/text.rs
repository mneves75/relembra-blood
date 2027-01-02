//! Text rules: search terms, what may be stored, escaping and number formats.
//! They follow `packages/core` and the store's C layer, so both builds index and refuse alike.

use std::fmt::Write;

use unicode_normalization::UnicodeNormalization;
use unicode_properties::{GeneralCategory, GeneralCategoryGroup, UnicodeGeneralCategory};

#[rustfmt::skip]
const STOP_WORDS: &[&str] = &[
    "a", "o", "e", "de", "da", "do", "das", "dos", "em", "no", "na", "nos", "nas",
    "um", "uma", "uns", "umas", "para", "por", "com", "sem", "que", "se", "ao", "aos",
    "as", "os", "ou", "mas", "como", "mais", "muito", "ja", "nao", "sim", "seu", "sua",
    "seus", "suas", "ele", "ela", "eles", "elas", "isso", "esse", "essa", "este", "esta",
    "foi", "ser", "sao", "tem", "ter", "pra", "pro", "pela", "pelo", "pelas", "pelos",
    "the", "an", "and", "or", "of", "to", "in", "on", "at", "for", "with", "without",
    "is", "are", "was", "were", "be", "been", "it", "its", "this", "that", "these",
    "those", "by", "from", "not", "yes", "does", "did",
];

/// How often one term occurs: in all, and outside the stop words.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TermCount {
    pub term: String,
    pub all: u32,
    pub kept: u32,
}

/// The terms of one text, as written and stemmed.
#[derive(Debug, Default)]
pub struct Terms {
    pub exact: Vec<TermCount>,
    pub stems: Vec<TermCount>,
    pub length_all: u32,
    pub length_kept: u32,
}

/// Reduces a folded term to the form its plural shares.
pub fn stem(term: &str) -> String {
    if !term.ends_with('s') || term.chars().nth(3).is_none() {
        return term.to_owned();
    }
    for (ending, singular) in [
        ("ies", "y"),
        ("oes", "ao"),
        ("aes", "ao"),
        ("ais", "al"),
        ("eis", "el"),
        ("ns", "m"),
        ("res", "r"),
        ("ses", "s"),
        ("zes", "z"),
    ] {
        if let Some(base) = term.strip_suffix(ending) {
            return format!("{base}{singular}");
        }
    }
    match term.strip_suffix('s') {
        Some(base) if !base.ends_with(['s', 'u', 'i']) => base.to_owned(),
        _ => term.to_owned(),
    }
}

fn count(list: &mut Vec<TermCount>, term: &str, kept: u32) {
    // A memory holds at most 280 bytes, so a scan beats hashing.
    if let Some(found) = list.iter_mut().find(|t| t.term == term) {
        found.all += 1;
        found.kept += kept;
    } else {
        list.push(TermCount { term: term.to_owned(), all: 1, kept });
    }
}

pub fn terms(text: &str) -> Terms {
    let mut out = Terms::default();
    let folded = if text.is_ascii() {
        text.to_ascii_lowercase()
    } else {
        text.nfkd()
            .filter(|c| c.general_category() != GeneralCategory::NonspacingMark)
            .collect::<String>()
            .to_lowercase()
    };
    let separator = |c: char| {
        if c.is_ascii() {
            !c.is_ascii_alphanumeric()
        } else {
            !matches!(
                c.general_category_group(),
                GeneralCategoryGroup::Letter | GeneralCategoryGroup::Number
            )
        }
    };
    for word in folded.split(separator) {
        let mut chars = word.chars();
        let Some(first) = chars.next() else { continue };
        if chars.next().is_none() && first.general_category() != GeneralCategory::DecimalNumber {
            continue;
        }
        let kept = u32::from(!STOP_WORDS.contains(&word));
        out.length_all += 1;
        out.length_kept += kept;
        count(&mut out.exact, word, kept);
        count(&mut out.stems, &stem(word), kept);
    }
    out
}

fn is_bidi(c: char) -> bool {
    matches!(c, '\u{61c}' | '\u{200e}' | '\u{200f}' | '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}')
}

fn is_zero_width(c: char) -> bool {
    matches!(c, '\u{180e}' | '\u{200b}'..='\u{200d}' | '\u{2060}' | '\u{feff}')
}

/// Why a text may not be stored, or `None` when it may.
pub fn violation(text: &str, max_bytes: usize) -> Option<&'static str> {
    if text.bytes().all(|b| matches!(b, b' ' | b'\t' | b'\r' | b'\n')) {
        return Some("blank");
    }
    if text.len() > max_bytes {
        return Some("too-long");
    }
    for c in text.chars() {
        match c {
            '\n'..='\r' | '\u{85}' | '\u{2028}' | '\u{2029}' => return Some("multi-line"),
            _ if is_bidi(c) => return Some("bidi-character"),
            _ if is_zero_width(c) => return Some("zero-width-character"),
            '\u{ad}' | '\u{2061}'..='\u{2064}' => return Some("format-character"),
            _ if c.is_control() => return Some("control-character"),
            _ => {}
        }
    }
    has_credential(text).then_some("credential")
}

/// A token prefix, how many characters must follow it, and which of `-` and `_` count.
const TOKENS: &[(&str, usize, &str)] = &[
    ("ghp_", 36, ""),
    ("gho_", 36, ""),
    ("ghu_", 36, ""),
    ("ghs_", 36, ""),
    ("ghr_", 36, ""),
    ("github_pat_", 50, "_"),
    ("glpat-", 20, "-_"),
    ("sk-", 20, "-_"),
    ("sk_live_", 16, ""),
    ("rk_live_", 16, ""),
    ("sk_test_", 16, ""),
    ("rk_test_", 16, ""),
    ("xoxb-", 10, "-"),
    ("xoxp-", 10, "-"),
    ("xoxa-", 10, "-"),
    ("xoxr-", 10, "-"),
    ("xoxs-", 10, "-"),
    ("AIza", 35, "-_"),
    ("npm_", 36, ""),
    ("hf_", 30, ""),
];

const SECRET_KEYS: &[&str] = &[
    "password",
    "passwd",
    "pwd",
    "secret",
    "token",
    "api_key",
    "api-key",
    "apikey",
    "access_key",
    "access-key",
    "credential",
    "accesskey",
];

fn has_credential(text: &str) -> bool {
    (text.contains("-----BEGIN ") && text.contains("PRIVATE KEY"))
        || TOKENS.iter().any(|&(prefix, tail, extra)| has_token(text, prefix, tail, extra))
        || has_token(&text.to_ascii_lowercase(), "bearer ", 20, "-_")
        || has_jwt(text)
        || has_aws_key(text)
        || has_url_credentials(text)
        || has_secret_assignment(text)
}

/// Where `needle` starts a word of `text`.
fn word_starts<'t>(text: &'t str, needle: &'t str) -> impl Iterator<Item = usize> + 't {
    text.match_indices(needle)
        .map(|(at, _)| at)
        .filter(|&at| at == 0 || !text.as_bytes()[at - 1].is_ascii_alphanumeric())
}

fn has_token(text: &str, prefix: &str, min_tail: usize, extra: &str) -> bool {
    word_starts(text, prefix).any(|at| {
        text.as_bytes()[at + prefix.len()..]
            .iter()
            .take_while(|b| b.is_ascii_alphanumeric() || extra.as_bytes().contains(b))
            .count()
            >= min_tail
    })
}

fn has_jwt(text: &str) -> bool {
    word_starts(text, "eyJ").any(|at| {
        let mut rest = &text[at..];
        for prefix in ["eyJ", "eyJ", ""] {
            let Some(value) = rest.strip_prefix(prefix) else { return false };
            let n = value
                .bytes()
                .take_while(|b| b.is_ascii_alphanumeric() || b"-_".contains(b))
                .count();
            if n < 8 {
                return false;
            }
            if prefix.is_empty() {
                return true;
            }
            let Some(next) = value[n..].strip_prefix('.') else { return false };
            rest = next;
        }
        false
    })
}

fn has_aws_key(text: &str) -> bool {
    ["AKIA", "ASIA"].iter().flat_map(|prefix| word_starts(text, prefix)).any(|at| {
        let bytes = text.as_bytes();
        bytes.get(at + 4..at + 20).is_some_and(|key| {
            key.iter().all(|b| b.is_ascii_uppercase() || b.is_ascii_digit())
                && !bytes.get(at + 20).is_some_and(u8::is_ascii_alphanumeric)
        })
    })
}

fn has_url_credentials(text: &str) -> bool {
    text.match_indices("://").any(|(at, _)| {
        let host = text[at + 3..].split([' ', '\t', '/']).next().unwrap_or_default();
        host.split_once(':').is_some_and(|(_, rest)| rest.contains('@'))
    })
}

fn has_secret_assignment(text: &str) -> bool {
    text.match_indices(['=', ':']).any(|(at, _)| {
        let before = text[..at].trim_end_matches([' ', '\t']);
        let before = before.strip_suffix(['"', '\'']).unwrap_or(before);
        let key_start = before
            .rfind(|c: char| !(c.is_ascii_alphanumeric() || c == '_' || c == '-'))
            .map_or(0, |i| i + before[i..].chars().next().map_or(1, char::len_utf8));
        let key = before[key_start..].to_ascii_lowercase();
        let key = key.strip_suffix('s').unwrap_or(&key);
        if !SECRET_KEYS.iter().any(|name| key.ends_with(name)) {
            return false;
        }
        let after = text[at + 1..].trim_start_matches([' ', '\t']);
        let value = match after.chars().next() {
            Some(quote @ ('"' | '\'')) => after[1..].split(quote).next(),
            _ => after
                .split([' ', '\t'])
                .next()
                .map(|s| s.trim_end_matches(['.', ',', ';', ':', '!', '?', ')', ']'])),
        }
        .unwrap_or_default();
        value.encode_utf16().count() >= 8
            && !is_reference(value)
            && value.bytes().any(|b| !b.is_ascii_alphabetic() && !matches!(b, b' ' | b'\t'))
    })
}

/// A value that points at a secret without holding it, such as `$TOKEN` or `<token>`.
fn is_reference(value: &str) -> bool {
    value.starts_with('$')
        || (value.starts_with('<') && value.ends_with('>'))
        || (value.starts_with('%') && value.ends_with('%'))
        || (value.starts_with("{{") && value.ends_with("}}"))
}

/// Appends `s` as a JSON string, quotes included.
pub fn push_json(out: &mut String, s: &str) {
    out.push('"');
    let mut from = 0;
    for (i, b) in s.bytes().enumerate() {
        let escape = match b {
            b'"' => "\\\"",
            b'\\' => "\\\\",
            b'\n' => "\\n",
            b'\r' => "\\r",
            b'\t' => "\\t",
            0x08 => "\\b",
            0x0c => "\\f",
            0..0x20 => "",
            _ => continue,
        };
        out.push_str(&s[from..i]);
        if escape.is_empty() {
            push_fmt(out, format_args!("\\u{b:04x}"));
        } else {
            out.push_str(escape);
        }
        from = i + 1;
    }
    out.push_str(&s[from..]);
    out.push('"');
}

/// Appends `s` so that it can neither close an element nor hide characters inside one.
pub fn push_xml(out: &mut String, s: &str) {
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\u{2028}' | '\u{2029}' => push_fmt(out, format_args!("&#{};", u32::from(c))),
            _ if c.is_control() || is_bidi(c) || is_zero_width(c) => {
                push_fmt(out, format_args!("&#{};", u32::from(c)));
            }
            _ => out.push(c),
        }
    }
}

pub fn push_fmt(out: &mut String, args: std::fmt::Arguments<'_>) {
    out.write_fmt(args).expect("writing to a String does not fail");
}

/// Milliseconds since 1970 as `2026-12-31T23:59:59.000Z`.
pub fn push_iso(out: &mut String, ms: i64) {
    let (days, ms) = (ms.div_euclid(86_400_000), ms.rem_euclid(86_400_000));
    // Days to a civil date, counting years from 1 March so the leap day comes last.
    // https://howardhinnant.github.io/date_algorithms.html#civil_from_days
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let day_of_era = z.rem_euclid(146_097);
    let year_of_era =
        (day_of_era - day_of_era / 1_460 + day_of_era / 36_524 - day_of_era / 146_096) / 365;
    let day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let shifted = (5 * day_of_year + 2) / 153;
    let day = day_of_year - (153 * shifted + 2) / 5 + 1;
    let month = if shifted < 10 { shifted + 3 } else { shifted - 9 };
    let year = year_of_era + era * 400 + i64::from(month <= 2);
    let (s, ms) = (ms / 1000, ms % 1000);
    push_fmt(
        out,
        format_args!(
            "{year:04}-{month:02}-{day:02}T{:02}:{:02}:{:02}.{ms:03}Z",
            s / 3600,
            s / 60 % 60,
            s % 60
        ),
    );
}

/// Appends `x` as C's `%.17g` does, which is how the released CLI prints scores.
pub fn push_g17(out: &mut String, x: f64) {
    let scientific = format!("{x:.16e}");
    let (digits, exponent) = scientific.split_once('e').unwrap_or((&scientific, "0"));
    let exponent: i32 = exponent.parse().unwrap_or(0);
    let trim = |s: &str| match s.contains('.') {
        true => s.trim_end_matches('0').trim_end_matches('.').to_owned(),
        false => s.to_owned(),
    };
    if (-4..17).contains(&exponent) {
        let places = usize::try_from(16 - exponent).unwrap_or(0);
        out.push_str(&trim(&format!("{x:.places$}")));
    } else {
        let sign = if exponent < 0 { '-' } else { '+' };
        push_fmt(out, format_args!("{}e{sign}{:02}", trim(digits), exponent.abs()));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn exact(text: &str) -> Vec<String> {
        terms(text).exact.into_iter().map(|t| t.term).collect()
    }

    #[test]
    fn folds_accents_and_drops_single_letters() {
        assert_eq!(
            exact("Configurações de produção e bancos"),
            ["configuracoes", "de", "producao", "bancos"]
        );
        assert_eq!(exact("cafe\u{301} 7 x"), ["cafe", "7"]);
        let t = terms("o banco de dados");
        assert_eq!((t.length_all, t.length_kept), (3, 2));
    }

    #[test]
    fn stems_plurals_like_the_product() {
        for (term, want) in [
            ("configuracoes", "configuracao"),
            ("policies", "policy"),
            ("bancos", "banco"),
            ("status", "status"),
            ("canais", "canal"),
            ("papeis", "papel"),
            ("imagens", "imagem"),
            ("flores", "flor"),
            ("caches", "cache"),
            ("glass", "glass"),
            ("as", "as"),
        ] {
            assert_eq!(stem(term), want, "stem of {term}");
        }
    }

    #[test]
    fn refuses_what_the_product_refuses() {
        let github = format!("token ghp_{}", "a1".repeat(18));
        let aws = format!("key AKIA{}", "A1".repeat(8));
        for (text, want) in [
            ("   ", Some("blank")),
            ("one\ntwo", Some("multi-line")),
            ("bad\u{202e}bidi", Some("bidi-character")),
            ("bad\u{200b}zw", Some("zero-width-character")),
            ("soft\u{ad}hyphen", Some("format-character")),
            ("bell\u{7}", Some("control-character")),
            ("tab\tis a control", Some("control-character")),
            (github.as_str(), Some("credential")),
            (aws.as_str(), Some("credential")),
            ("password=supersecret123", Some("credential")),
            ("é password: 'supersecret123'", Some("credential")),
            ("password=${DB_PASSWORD}", None),
            ("password=short", None),
            ("https://user:pass@host/x", Some("credential")),
            ("https://host:8080/a@b", None),
            ("Authorization: Bearer abcdefghijklmnopqrstuvwx", Some("credential")),
            ("PostgreSQL pool size is 16", None),
        ] {
            assert_eq!(violation(text, 280), want, "{text:?}");
        }
        assert_eq!(violation(&"x".repeat(281), 280), Some("too-long"));
        assert_eq!(violation(&"x".repeat(280), 280), None);
    }

    #[test]
    fn escapes_both_formats() {
        let mut json = String::new();
        push_json(&mut json, "a\"b\\c\n\u{1}é");
        assert_eq!(json, "\"a\\\"b\\\\c\\n\\u0001é\"");
        let mut xml = String::new();
        push_xml(&mut xml, "<a \"b\" & c>\u{200b}");
        assert_eq!(xml, "&lt;a &quot;b&quot; &amp; c&gt;&#8203;");
    }

    #[test]
    fn formats_times_and_scores_like_c() {
        for (ms, want) in [
            (0, "1970-01-01T00:00:00.000Z"),
            (951_782_400_123, "2000-02-29T00:00:00.123Z"),
            (1_798_761_599_999, "2026-12-31T23:59:59.999Z"),
            (-1, "1969-12-31T23:59:59.999Z"),
        ] {
            let mut out = String::new();
            push_iso(&mut out, ms);
            assert_eq!(out, want);
        }
        for (x, want) in [
            (1e9, "1000000000"),
            (0.5, "0.5"),
            (1.2199390377855, "1.2199390377854999"),
            (0.1 + 0.2, "0.30000000000000004"),
            (1.0 / 3.0, "0.33333333333333331"),
            (0.000_012_5, "1.2500000000000001e-05"),
            (1e15, "1000000000000000"),
        ] {
            let mut out = String::new();
            push_g17(&mut out, x);
            assert_eq!(out, want);
        }
    }
}
