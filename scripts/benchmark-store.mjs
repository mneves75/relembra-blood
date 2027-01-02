import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";

// Each synthetic row has distinct, non-stop terms whose stems equal their exact forms.
// Derive the text, postings and lengths from the same list so the index covers every word.
export function seed(home, total, scope) {
  const db = new DatabaseSync(join(home, "relembra.db"));
  const now = 1750000000000;
  let length = 0;
  const every = Math.max(1, Math.floor(total / Math.max(50, total / 200)));
  db.exec("BEGIN IMMEDIATE");
  const evt = db.prepare("INSERT INTO events (kind, memory_id, scope, body) VALUES ('note', ?, ?, ?)");
  const mem = db.prepare(
    "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin) VALUES (?, ?, ?, ?, ?, 1, ?, ?, ?, 'live', NULL, NULL, NULL) RETURNING position",
  );
  const doc = db.prepare("INSERT INTO term_docs (position, memory_id, scope, seq, length_all, length_kept) VALUES (?, ?, ?, ?, ?, ?)");
  const post = db.prepare("INSERT INTO term_postings (scope, form, term, position, count_all, count_kept) VALUES (?, ?, ?, ?, 1, 1)");
  for (let i = 0; i < total; i++) {
    const id = `synthetic-${String(i).padStart(6, "0")}`;
    const word = i % every === 0 ? "harbor" : `topic${i % 100}`;
    const terms = ["memory", "entry", word, `shard${i}`, "value"];
    const text = terms.join(" ");
    length += terms.length;
    const provenance = { agent: "bench", harness: "site", model: "none", host: "synthetic", trust: "agent", opId: `op-${i}` };
    evt.run(id, scope, JSON.stringify({ format: 1, kind: "note", seq: i + 1, memoryId: id, scope: scope, principalId: "uid-0", pinned: i < 5, revision: { number: 1, text, at: now, provenance } }));
    const pos = mem.get(id, scope, i + 1, i < 5 ? 1 : 0, now, text, now, JSON.stringify(provenance)).position;
    doc.run(pos, id, scope, i + 1, terms.length, terms.length);
    for (const term of terms) {
      post.run(scope, 0, term, pos);
      post.run(scope, 1, term, pos);
    }
  }
  db.prepare("INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?, ?, ?, ?)").run(scope, total, length, length);
  db.exec("COMMIT");
  db.exec("PRAGMA wal_checkpoint(TRUNCATE)");
  db.close();
}
