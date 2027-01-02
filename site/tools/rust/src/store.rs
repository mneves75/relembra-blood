//! The store: the same SQLite file, checks and rows as the released binaries.

use std::cmp::Reverse;
use std::collections::HashMap;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use std::{fs, io};

use rusqlite::config::DbConfig;
use rusqlite::{Connection, OpenFlags, OptionalExtension, Row, TransactionBehavior, params};
use sha2::{Digest, Sha256};

use crate::error::{Error, Result};
use crate::text;

/// The only schema this build reads and writes. It never migrates a store.
const SCHEMA_VERSION: i64 = 6;
const BUSY_TIMEOUT: Duration = Duration::from_secs(5);
const READ_BUSY_TIMEOUT: Duration = Duration::from_secs(1);

pub const MAX_MEMORY_BYTES: usize = 280;
const MAX_LABEL_BYTES: usize = 128;
const MAX_OP_ID_BYTES: usize = 256;
const MAX_QUERY_TERMS: usize = 32;

const BM25_K1: f64 = 1.2;
const BM25_B: f64 = 0.75;
/// What a match on the stem is worth next to one on the word as written.
const STEM_WEIGHT: f64 = 0.5;
/// The score of a query that is a memory's own id.
const EXACT_ID_SCORE: f64 = 1e9;

const MEMORY_COLUMNS: &str = "id, scope, seq, pinned, noted_at, revision_number, text, revised_at, \
                              provenance, status, superseded_by, sources, origin";

const WAKE_OPEN: &str = "<wake>\n";
const WAKE_CLOSE: &str = "</wake>";
/// An index entry without its id. No line that names a memory is shorter.
const INDEX_FRAME: usize = "<index id=\"\"/>\n".len();

/// One row of `memories`.
#[derive(Debug, Clone)]
pub struct Memory {
    pub id: String,
    scope: String,
    seq: i64,
    pinned: bool,
    noted_at: i64,
    revision: i64,
    text: String,
    revised_at: i64,
    provenance: String,
    status: String,
    superseded_by: Option<String>,
    sources: Option<String>,
    origin: Option<String>,
}

impl Memory {
    fn from_row(row: &Row<'_>) -> rusqlite::Result<Self> {
        Ok(Self {
            id: row.get(0)?,
            scope: row.get(1)?,
            seq: row.get(2)?,
            pinned: row.get(3)?,
            noted_at: row.get(4)?,
            revision: row.get(5)?,
            text: row.get(6)?,
            revised_at: row.get(7)?,
            provenance: row.get(8)?,
            status: row.get(9)?,
            superseded_by: row.get(10)?,
            sources: row.get(11)?,
            origin: row.get(12)?,
        })
    }

    fn trust(&self) -> &'static str {
        if self.provenance.contains(r#""trust":"owner""#) {
            "owner"
        } else if self.provenance.contains(r#""trust":"agent""#) {
            "agent"
        } else {
            "untrusted"
        }
    }

    pub fn push_json(&self, out: &mut String) {
        out.push_str("{\"id\":");
        text::push_json(out, &self.id);
        out.push_str(",\"scope\":");
        text::push_json(out, &self.scope);
        text::push_fmt(
            out,
            format_args!(
                ",\"seq\":{},\"pinned\":{},\"notedAt\":{},\"revision\":{{\"number\":{},\"text\":",
                self.seq, self.pinned, self.noted_at, self.revision
            ),
        );
        text::push_json(out, &self.text);
        text::push_fmt(out, format_args!(",\"at\":{},\"provenance\":", self.revised_at));
        out.push_str(if self.provenance.is_empty() { "{}" } else { &self.provenance });
        out.push_str("},\"status\":");
        text::push_json(out, &self.status);
        if let Some(id) = &self.superseded_by {
            out.push_str(",\"supersededBy\":");
            text::push_json(out, id);
        }
        // These two columns already hold JSON.
        for (key, json) in [("sources", &self.sources), ("origin", &self.origin)] {
            if let Some(json) = json {
                text::push_fmt(out, format_args!(",\"{key}\":{json}"));
            }
        }
        out.push('}');
    }

    pub fn push_xml(&self, out: &mut String) {
        out.push_str("<memory id=\"");
        text::push_xml(out, &self.id);
        out.push_str("\" scope=\"");
        text::push_xml(out, &self.scope);
        text::push_fmt(out, format_args!("\" rev=\"{}\" at=\"", self.revision));
        text::push_iso(out, self.revised_at);
        text::push_fmt(out, format_args!("\" trust=\"{}\">", self.trust()));
        text::push_xml(out, &self.text);
        out.push_str("</memory>");
    }
}

/// A memory and how well it answers the query.
#[derive(Debug)]
pub struct Hit {
    pub memory: Memory,
    pub score: f64,
}

#[derive(Debug)]
pub struct Found {
    pub hits: Vec<Hit>,
    /// The query held nothing to search for, which is not the same as no match.
    pub no_terms: bool,
}

/// A rendered block and the memories whose text it shows.
#[derive(Debug)]
pub struct Block {
    pub text: String,
    pub ids: Vec<String>,
}

/// Who writes, as recorded with every memory.
#[derive(Debug, Clone)]
pub struct Writer {
    pub agent: String,
    pub harness: String,
    pub model: String,
    pub host: String,
}

/// A memory to write.
#[derive(Debug)]
pub struct Draft<'a> {
    pub text: &'a str,
    pub pinned: bool,
    pub trust: &'a str,
    pub source: Option<&'a str>,
    pub op_id: String,
}

/// What `check` reports.
#[derive(Debug)]
pub struct Report {
    pub schema_version: i64,
    pub events: u64,
    pub memories: i64,
    pub erasure_work: i64,
    pub erasure_carriers: i64,
    pub scrub_pending: bool,
}

#[derive(Debug)]
pub struct Store {
    db: Connection,
    scope: String,
}

impl Store {
    /// Opens the store for writing, with the same durability and erasure settings as the product.
    pub fn open(path: &Path, scope: &str) -> Result<Self> {
        check_private(path)?;
        let flags = OpenFlags::SQLITE_OPEN_READ_WRITE | OpenFlags::SQLITE_OPEN_NO_MUTEX;
        let db = Connection::open_with_flags(path, flags)?;
        harden(&db, BUSY_TIMEOUT)?;
        db.execute_batch(
            "PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL; PRAGMA foreign_keys = ON; \
             PRAGMA secure_delete = ON;",
        )?;
        let erases: i64 = db.query_row("PRAGMA secure_delete", [], |row| row.get(0))?;
        if erases != 1 {
            return Err(Error::StoreFile("secure-delete"));
        }
        let store = Self { db, scope: scope.to_owned() };
        store.check_current()?;
        // SQLite may have created the side files just now.
        check_private(path)?;
        Ok(store)
    }

    /// Opens without writing when the side files allow it, and for writing otherwise: a WAL store
    /// that nobody has open needs its `-shm` file created before it can be read.
    pub fn open_to_read(path: &Path, scope: &str) -> Result<Self> {
        check_private(path)?;
        if !side_file(path, "-wal").exists() || !side_file(path, "-shm").exists() {
            return Self::open(path, scope);
        }
        let uri = format!(
            "file:{}?mode=ro&readonly_shm=1",
            path.display().to_string().replace('%', "%25").replace('?', "%3f").replace('#', "%23")
        );
        let flags = OpenFlags::SQLITE_OPEN_READ_ONLY
            | OpenFlags::SQLITE_OPEN_URI
            | OpenFlags::SQLITE_OPEN_NO_MUTEX;
        let Ok(db) = Connection::open_with_flags(uri, flags) else {
            return Self::open(path, scope);
        };
        harden(&db, READ_BUSY_TIMEOUT)?;
        let store = Self { db, scope: scope.to_owned() };
        match store.check_current() {
            Ok(()) => Ok(store),
            Err(_) => Self::open(path, scope),
        }
    }

    /// Refuses another schema, and a store whose last erasure still has to be scrubbed.
    fn check_current(&self) -> Result<()> {
        let version: i64 = self.db.query_row(
            "SELECT coalesce(max(version), 0) FROM schema_version",
            [],
            |row| row.get(0),
        )?;
        if version != SCHEMA_VERSION || self.scrub_pending()? {
            return Err(Error::Integrity);
        }
        Ok(())
    }

    fn scrub_pending(&self) -> Result<bool> {
        let sql = "SELECT redacted > scrubbed FROM wal_scrub WHERE id = 1";
        Ok(self.db.query_row(sql, [], |row| row.get(0))?)
    }

    /// The live memories that match `query`, best first.
    pub fn find(&self, query: &str, limit: usize) -> Result<Found> {
        // One read transaction, so the ranking and the rows come from the same snapshot.
        let tx = self.db.unchecked_transaction()?;
        let found = match self.by_id(query.trim())? {
            Some(memory) => {
                Found { hits: vec![Hit { memory, score: EXACT_ID_SCORE }], no_terms: false }
            }
            None => self.rank(query, limit)?,
        };
        tx.commit()?;
        Ok(found)
    }

    fn by_id(&self, id: &str) -> Result<Option<Memory>> {
        if id.is_empty() || id.len() > 256 || id.contains([' ', '\t']) {
            return Ok(None);
        }
        let sql = format!(
            "SELECT {MEMORY_COLUMNS} FROM memories WHERE id = ?1 AND scope = ?2 AND status = 'live'"
        );
        let mut select = self.db.prepare_cached(&sql)?;
        Ok(select.query_row([id, &self.scope], Memory::from_row).optional()?)
    }

    fn rank(&self, query: &str, limit: usize) -> Result<Found> {
        let terms = text::terms(query);
        // A query made only of stop words searches for them.
        let keep_stops = terms.length_kept == 0;
        let words: Vec<&str> = terms
            .exact
            .iter()
            .filter(|t| keep_stops || t.kept > 0)
            .map(|t| t.term.as_str())
            .take(MAX_QUERY_TERMS)
            .collect();
        if words.is_empty() {
            return Ok(Found { hits: Vec::new(), no_terms: true });
        }
        let Some((docs, average)) = self.scope_lengths(keep_stops)? else {
            return Ok(Found { hits: Vec::new(), no_terms: false });
        };

        let mut scores: HashMap<i64, Score> = HashMap::new();
        for word in words {
            let mut matched: HashMap<i64, f64> = HashMap::new();
            for (form, term, weight) in
                [(0, word, 1.0), (1, text::stem(word).as_str(), STEM_WEIGHT)]
            {
                let postings = self.postings(form, term, keep_stops)?;
                let count = postings.len() as f64;
                let idf = (1.0 + (docs - count + 0.5) / (count + 0.5)).ln();
                for p in postings {
                    let norm = BM25_K1 * (1.0 - BM25_B + (BM25_B * p.length) / average);
                    let part = weight * ((idf * p.count * (BM25_K1 + 1.0)) / (p.count + norm));
                    // The word as written comes first and wins over its stem.
                    matched.entry(p.position).or_insert(part);
                    scores.entry(p.position).or_insert(Score { seq: p.seq, total: 0.0 });
                }
            }
            for (position, part) in matched {
                if let Some(score) = scores.get_mut(&position) {
                    score.total += part;
                }
            }
        }

        let mut ranked: Vec<(i64, Score)> =
            scores.into_iter().filter(|(_, score)| score.total > 0.0).collect();
        ranked.sort_unstable_by(|(_, a), (_, b)| {
            b.total.total_cmp(&a.total).then_with(|| b.seq.cmp(&a.seq))
        });

        let sql = format!(
            "SELECT {MEMORY_COLUMNS}, (SELECT memory_id FROM term_docs d WHERE d.position = m.position) \
             FROM memories m WHERE position = ?1 AND status = 'live'"
        );
        let mut select = self.db.prepare_cached(&sql)?;
        let mut hits = Vec::with_capacity(limit.min(ranked.len()));
        for (position, score) in ranked {
            if hits.len() == limit {
                break;
            }
            let row = select
                .query_row([position], |row| Ok((Memory::from_row(row)?, row.get(13)?)))
                .optional()?;
            let Some((memory, indexed_id)) = row else { continue };
            let indexed_id: String = indexed_id;
            if memory.id != indexed_id || memory.scope != self.scope {
                return Err(Error::Integrity);
            }
            hits.push(Hit { memory, score: score.total });
        }
        Ok(Found { hits, no_terms: false })
    }

    /// How many memories the scope holds and their average length, or `None` for an empty scope.
    fn scope_lengths(&self, keep_stops: bool) -> Result<Option<(f64, f64)>> {
        let sql = "SELECT memories, length_all, length_kept FROM term_scopes WHERE scope = ?1";
        let mut select = self.db.prepare_cached(sql)?;
        let row = select
            .query_row([&self.scope], |row| {
                let length: i64 = row.get(if keep_stops { 1 } else { 2 })?;
                Ok((row.get::<_, i64>(0)? as f64, length as f64))
            })
            .optional()?;
        Ok(row.filter(|&(docs, _)| docs > 0.0).map(|(docs, length)| {
            let average = length / docs;
            (docs, if average > 0.0 { average } else { 1.0 })
        }))
    }

    fn postings(&self, form: i64, term: &str, keep_stops: bool) -> Result<Vec<Posting>> {
        let mut select = self.db.prepare_cached(
            "SELECT p.position, p.count_all, p.count_kept, d.seq, d.length_all, d.length_kept \
             FROM term_postings p JOIN term_docs d ON d.position = p.position AND d.scope = p.scope \
             WHERE p.scope = ?1 AND p.form = ?2 AND p.term = ?3",
        )?;
        let (count, length) = if keep_stops { (1, 4) } else { (2, 5) };
        let rows = select.query_map(params![self.scope, form, term], |row| {
            Ok(Posting {
                position: row.get(0)?,
                count: row.get::<_, i64>(count)? as f64,
                seq: row.get(3)?,
                length: row.get::<_, i64>(length)? as f64,
            })
        })?;
        let mut out: Vec<Posting> = rows.collect::<rusqlite::Result<_>>()?;
        out.retain(|p| p.count > 0.0);
        Ok(out)
    }

    /// The block a session starts with: pinned memories, then recent ones, then ids of the rest.
    pub fn wake(&self, budget: usize) -> Result<Block> {
        if budget < WAKE_OPEN.len() + WAKE_CLOSE.len() {
            return Err(Error::Budget);
        }
        let tx = self.db.unchecked_transaction()?;
        // Order by small keys first, so that only the rows that are shown get read in full.
        // Validate every live row's metadata here, matching TS render.ts validate phase.
        let mut order: Vec<(u8, Reverse<i64>, i64, u32)> = {
            let mut select = self.db.prepare_cached(
                "SELECT CASE WHEN instr(provenance, '\"trust\":\"untrusted\"') THEN 2 \
                             WHEN pinned THEN 0 ELSE 1 END, seq, position, octet_length(id), \
                        CASE WHEN typeof(id) != 'text' OR id = '' OR octet_length(id) > 128 \
                               OR typeof(scope) != 'text' OR scope = '' OR octet_length(scope) > 256 \
                               OR typeof(revision_number) != 'integer' OR revision_number < 1 OR revision_number > 9007199254740991 \
                               OR typeof(revised_at) != 'integer' OR revised_at < -8640000000000000 OR revised_at > 8640000000000000 \
                             THEN 1 ELSE 0 END \
                 FROM memories WHERE scope = ?1 AND status = 'live'",
            )?;
            let rows = select.query_map([&self.scope], |row| {
                let bad_meta: i64 = row.get(4)?;
                Ok((bad_meta, (row.get(0)?, Reverse(row.get(1)?), row.get(2)?, row.get(3)?)))
            })?;
            let mut out = Vec::new();
            for row in rows {
                let (bad_meta, key) = row?;
                if bad_meta != 0 {
                    return Err(Error::Integrity);
                }
                out.push(key);
            }
            out
        };
        order.sort_unstable();

        let sql = format!("SELECT {MEMORY_COLUMNS} FROM memories WHERE position = ?1");
        let mut select = self.db.prepare_cached(&sql)?;
        let mut block = Block { text: String::with_capacity(budget.min(1 << 20)), ids: Vec::new() };
        block.text.push_str(WAKE_OPEN);
        let end = budget - WAKE_CLOSE.len();
        let mut phase = 0u8;
        for (_, _, position, id_bytes) in order {
            let start = block.text.len();
            if phase == 0 {
                let memory = select.query_row([position], Memory::from_row)?;
                memory.push_xml(&mut block.text);
                block.text.push('\n');
                if block.text.len() <= end {
                    block.ids.push(memory.id);
                    continue;
                }
                phase = 1;
                block.text.truncate(start);
                block.text.push_str("<index id=\"");
                text::push_xml(&mut block.text, &memory.id);
                block.text.push_str("\"/>\n");
                if block.text.len() > end {
                    block.text.truncate(start);
                    break;
                }
            } else {
                if start + INDEX_FRAME + id_bytes as usize > end {
                    break;
                }
                let memory = select.query_row([position], Memory::from_row)?;
                block.text.push_str("<index id=\"");
                text::push_xml(&mut block.text, &memory.id);
                block.text.push_str("\"/>\n");
                if block.text.len() > end {
                    block.text.truncate(start);
                    break;
                }
            }
        }
        block.text.push_str(WAKE_CLOSE);
        drop(select);
        tx.commit()?;
        Ok(block)
    }

    /// Records which memories a reader received, so that erasing one can name who has it.
    pub fn record_exposure(&mut self, carrier: &str, ids: &[String]) -> Result<()> {
        let seen = {
            let mut select = self.db.prepare_cached(
                "SELECT 1 FROM exposures WHERE carrier_id = ?1 AND memory_id = ?2",
            )?;
            let mut all = true;
            for id in ids {
                all = all && select.exists([carrier, id])?;
            }
            all
        };
        if seen {
            return Ok(());
        }
        let now = now_ms();
        let tx = self.db.transaction_with_behavior(TransactionBehavior::Immediate)?;
        {
            let mut insert = tx.prepare_cached(
                "INSERT INTO exposures (carrier_id, memory_id, carrier_kind, first_seen) \
                 VALUES (?1, ?2, 'mcp', ?3) ON CONFLICT DO NOTHING",
            )?;
            let mut erased = tx.prepare_cached("SELECT 1 FROM tombstones WHERE id = ?1")?;
            for id in ids {
                insert.execute(params![carrier, id, now])?;
                if erased.exists([id])? {
                    return Err(Error::Redacted);
                }
            }
        }
        tx.commit()?;
        Ok(())
    }

    /// Writes one memory with its event, search terms and operation record. Repeating an operation
    /// id with the same content returns the first write's memory.
    pub fn note(&mut self, draft: &Draft<'_>, writer: &Writer) -> Result<Memory> {
        if let Some(rule) = text::violation(draft.text, MAX_MEMORY_BYTES) {
            return Err(Error::Guard(rule));
        }
        check_labels(draft, writer)?;
        let principal = format!("uid-{}", rustix::process::getuid().as_raw());
        let fingerprint = fingerprint(draft, writer, &self.scope, &principal);
        let provenance = provenance(draft, writer);
        let now = now_ms();

        // The write lock comes first, so nobody takes the event number read below.
        let tx = self.db.transaction_with_behavior(TransactionBehavior::Immediate)?;
        let earlier: Option<(Option<String>, String)> = tx
            .prepare_cached(
                "SELECT fingerprint, memory_id FROM ops WHERE principal_id = ?1 AND op_id = ?2",
            )?
            .query_row([&principal, &draft.op_id], |row| Ok((row.get(0)?, row.get(1)?)))
            .optional()?;
        let id = match earlier {
            Some((Some(print), id)) if print == fingerprint => id,
            Some(_) => return Err(Error::OpConflict),
            None => {
                let id = uuid_v4()?;
                let seq: i64 = tx
                    .prepare_cached("SELECT coalesce(max(seq), 0) + 1 FROM events")?
                    .query_row([], |row| row.get(0))?;
                let body = event_body(draft, seq, &id, &self.scope, &principal, now, &provenance);
                tx.prepare_cached(
                    "INSERT INTO events (seq, kind, memory_id, scope, body) \
                     VALUES (?1, 'note', ?2, ?3, ?4)",
                )?
                .execute(params![seq, id, self.scope, body])?;
                let position: i64 = tx
                    .prepare_cached(
                        "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, \
                         text, revised_at, provenance, status) \
                         VALUES (?1, ?2, ?3, ?4, ?5, 1, ?6, ?5, ?7, 'live') RETURNING position",
                    )?
                    .query_row(
                        params![id, self.scope, seq, draft.pinned, now, draft.text, provenance],
                        |row| row.get(0),
                    )?;
                index(&tx, position, &id, &self.scope, seq, draft.text)?;
                tx.prepare_cached(
                    "INSERT INTO ops (principal_id, op_id, fingerprint, memory_id, at, seq) \
                     VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
                )?
                .execute(params![
                    principal,
                    draft.op_id,
                    fingerprint,
                    id,
                    now,
                    seq
                ])?;
                id
            }
        };
        let sql = format!("SELECT {MEMORY_COLUMNS} FROM memories WHERE id = ?1");
        let memory = tx
            .prepare_cached(&sql)?
            .query_row([id], Memory::from_row)
            .optional()?
            .ok_or(Error::Integrity)?;
        tx.commit()?;
        Ok(memory)
    }

    /// Verifies the file and every event, and counts what the store holds.
    pub fn check(&self) -> Result<Report> {
        let verdict: String = self.db.query_row("PRAGMA integrity_check", [], |row| row.get(0))?;
        if verdict != "ok" {
            return Err(Error::Integrity);
        }
        let mut events = 0;
        let mut select = self.db.prepare("SELECT body FROM events")?;
        let mut rows = select.query([])?;
        while let Some(row) = rows.next()? {
            let body: serde_json::Value =
                serde_json::from_str(&row.get::<_, String>(0)?).map_err(|_| Error::Integrity)?;
            if !matches!(body["format"].as_i64(), Some(1 | 2)) {
                return Err(Error::Integrity);
            }
            events += 1;
        }
        let (erasure_work, erasure_carriers) = self.db.query_row(
            "SELECT count(DISTINCT seq), count(*) FROM erasure_pending",
            [],
            |row| Ok((row.get(0)?, row.get(1)?)),
        )?;
        Ok(Report {
            schema_version: SCHEMA_VERSION,
            events,
            memories: self.db.query_row("SELECT count(*) FROM memories", [], |row| row.get(0))?,
            erasure_work,
            erasure_carriers,
            scrub_pending: self.scrub_pending()?,
        })
    }
}

#[derive(Debug)]
struct Posting {
    position: i64,
    seq: i64,
    count: f64,
    length: f64,
}

#[derive(Debug)]
struct Score {
    seq: i64,
    total: f64,
}

fn harden(db: &Connection, busy: Duration) -> Result<()> {
    db.set_db_config(DbConfig::SQLITE_DBCONFIG_DEFENSIVE, true)?;
    db.set_db_config(DbConfig::SQLITE_DBCONFIG_DQS_DML, false)?;
    db.set_db_config(DbConfig::SQLITE_DBCONFIG_DQS_DDL, false)?;
    db.busy_timeout(busy)?;
    Ok(())
}

fn index(
    db: &Connection,
    position: i64,
    id: &str,
    scope: &str,
    seq: i64,
    text: &str,
) -> Result<()> {
    let terms = text::terms(text);
    let (all, kept) = (terms.length_all, terms.length_kept);
    db.prepare_cached(
        "INSERT INTO term_docs (position, memory_id, scope, seq, length_all, length_kept) \
         VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
    )?
    .execute(params![position, id, scope, seq, all, kept])?;
    db.prepare_cached(
        "INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?1, 1, ?2, ?3) \
         ON CONFLICT (scope) DO UPDATE SET memories = memories + 1, \
         length_all = length_all + excluded.length_all, \
         length_kept = length_kept + excluded.length_kept",
    )?
    .execute(params![scope, all, kept])?;
    let mut insert = db.prepare_cached(
        "INSERT INTO term_postings (scope, form, term, position, count_all, count_kept) \
         VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
    )?;
    for (form, list) in [(0, &terms.exact), (1, &terms.stems)] {
        for t in list {
            insert.execute(params![scope, form, t.term, position, t.all, t.kept])?;
        }
    }
    Ok(())
}

fn check_labels(draft: &Draft<'_>, writer: &Writer) -> Result<()> {
    let labels = [
        ("agent", Some(writer.agent.as_str()), MAX_LABEL_BYTES),
        ("harness", Some(writer.harness.as_str()), MAX_LABEL_BYTES),
        ("model", Some(writer.model.as_str()), MAX_LABEL_BYTES),
        ("host", Some(writer.host.as_str()), MAX_LABEL_BYTES),
        ("source", draft.source, MAX_LABEL_BYTES),
        ("opId", Some(draft.op_id.as_str()), MAX_OP_ID_BYTES),
    ];
    for (field, value, max) in labels {
        if let Some(rule) = value.and_then(|v| text::violation(v, max)) {
            return Err(Error::Provenance(format!("{field}:{rule}")));
        }
    }
    Ok(())
}

fn push_fields(out: &mut String, fields: &[(&str, &str)]) {
    for (i, (key, value)) in fields.iter().enumerate() {
        text::push_fmt(out, format_args!("{}\"{key}\":", if i == 0 { "" } else { "," }));
        text::push_json(out, value);
    }
}

fn provenance(draft: &Draft<'_>, writer: &Writer) -> String {
    let mut out = String::from("{");
    push_fields(
        &mut out,
        &[
            ("agent", &writer.agent),
            ("harness", &writer.harness),
            ("model", &writer.model),
            ("host", &writer.host),
        ],
    );
    if let Some(source) = draft.source {
        out.push(',');
        push_fields(&mut out, &[("source", source)]);
    }
    out.push(',');
    push_fields(&mut out, &[("trust", draft.trust), ("opId", &draft.op_id)]);
    out.push('}');
    out
}

fn event_body(
    draft: &Draft<'_>,
    seq: i64,
    id: &str,
    scope: &str,
    principal: &str,
    now: i64,
    provenance: &str,
) -> String {
    let mut out = format!("{{\"format\":1,\"kind\":\"note\",\"seq\":{seq},");
    push_fields(&mut out, &[("memoryId", id), ("scope", scope), ("principalId", principal)]);
    text::push_fmt(
        &mut out,
        format_args!(",\"pinned\":{},\"revision\":{{\"number\":1,", draft.pinned),
    );
    push_fields(&mut out, &[("text", draft.text)]);
    text::push_fmt(&mut out, format_args!(",\"at\":{now},\"provenance\":{provenance}}}}}"));
    out
}

/// What makes two writes the same operation.
fn fingerprint(draft: &Draft<'_>, writer: &Writer, scope: &str, principal: &str) -> String {
    let mut out = String::from("[1,\"note\"");
    for s in [scope, principal, draft.text] {
        out.push(',');
        text::push_json(&mut out, s);
    }
    text::push_fmt(&mut out, format_args!(",{}", draft.pinned));
    for s in [draft.trust, &writer.agent, &writer.harness, &writer.model, &writer.host] {
        out.push(',');
        text::push_json(&mut out, s);
    }
    out.push(',');
    match draft.source {
        Some(source) => text::push_json(&mut out, source),
        None => out.push_str("null"),
    }
    out.push(']');
    sha256_hex(&out)
}

pub fn sha256_hex(s: &str) -> String {
    hex(&Sha256::digest(s))
}

fn hex(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        text::push_fmt(&mut out, format_args!("{b:02x}"));
    }
    out
}

pub fn uuid_v4() -> Result<String> {
    let mut b = [0; 16];
    getrandom::fill(&mut b).map_err(|e| Error::Io(io::Error::other(e)))?;
    b[6] = (b[6] & 0x0f) | 0x40;
    b[8] = (b[8] & 0x3f) | 0x80;
    let h = hex(&b);
    Ok(format!("{}-{}-{}-{}-{}", &h[..8], &h[8..12], &h[12..16], &h[16..20], &h[20..]))
}

fn now_ms() -> i64 {
    // A clock before 1970 is a broken machine: record 0 rather than fail the write.
    let since = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
    i64::try_from(since.as_millis()).unwrap_or(i64::MAX)
}

fn side_file(path: &Path, suffix: &str) -> PathBuf {
    let mut name = path.as_os_str().to_owned();
    name.push(suffix);
    PathBuf::from(name)
}

/// Refuses a store that another account owns or can open. Symlinks are refused, not followed.
fn check_private(path: &Path) -> Result<()> {
    if let Some(dir) = path.parent()
        && let Ok(meta) = fs::symlink_metadata(dir)
    {
        check_owner(&meta, meta.is_dir())?;
    }
    match fs::symlink_metadata(path) {
        Ok(meta) => check_owner(&meta, meta.is_file())?,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Err(Error::NoStore),
        Err(e) => return Err(e.into()),
    }
    for suffix in ["-wal", "-shm", "-journal"] {
        match fs::symlink_metadata(side_file(path, suffix)) {
            Ok(meta) => check_owner(&meta, meta.is_file())?,
            Err(e) if e.kind() == io::ErrorKind::NotFound => {}
            Err(e) => return Err(e.into()),
        }
    }
    Ok(())
}

fn check_owner(meta: &fs::Metadata, right_type: bool) -> Result<()> {
    if !right_type {
        return Err(Error::StoreFile("type"));
    }
    if meta.uid() != rustix::process::geteuid().as_raw() {
        return Err(Error::StoreFile("owner"));
    }
    if meta.mode() & 0o077 != 0 {
        return Err(Error::StoreFile("mode"));
    }
    Ok(())
}
