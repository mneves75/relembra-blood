import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";

const root = resolve(import.meta.dirname, "..");
const bloodBin = join(root, "bin", "relembra");
const tsBin = resolve(root, "..", "relembra", "bin", "relembra");
const scope = "b2/bench20k";
const dir = mkdtempSync(join(tmpdir(), "rb-bench20k-"));

function stats(samples) {
  const s = [...samples].sort((a, b) => a - b);
  return {
    min: Number(s[0].toFixed(2)),
    median: Number(s[Math.floor(s.length / 2)].toFixed(2)),
    p95: Number(s[Math.min(s.length - 1, Math.floor(s.length * 0.95))].toFixed(2)),
    max: Number(s[s.length - 1].toFixed(2)),
  };
}

function measureCold(cmd, args, env, runs = 25) {
  const out = [];
  for (let i = 0; i < runs; i++) {
    const t0 = performance.now();
    const res = spawnSync(cmd, args, { env, encoding: "utf8" });
    const dt = performance.now() - t0;
    if (res.status !== 0) throw new Error(`${cmd} failed: ${res.stdout} ${res.stderr}`);
    out.push(dt);
  }
  return stats(out);
}

try {
  const env = { ...process.env, RELEMBRA_HOME: dir, RELEMBRA_SCOPE: scope };
  if (spawnSync(tsBin, ["init"], { env }).status !== 0) throw new Error("init failed");

  const dbPath = join(dir, "relembra.db");
  const db = new DatabaseSync(dbPath);
  const now = Date.now();
  db.exec("BEGIN IMMEDIATE");
  const insEvt = db.prepare("INSERT INTO events (kind, memory_id, scope, body) VALUES ('note', ?, ?, ?)");
  const insMem = db.prepare(
    "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin) VALUES (?, ?, ?, ?, ?, 1, ?, ?, ?, 'live', NULL, NULL, NULL) RETURNING position",
  );
  const insDoc = db.prepare(
    "INSERT INTO term_docs (position, memory_id, scope, seq, length_all, length_kept) VALUES (?, ?, ?, ?, 4, 4)",
  );
  const insPost = db.prepare(
    "INSERT INTO term_postings (scope, form, term, position, count_all, count_kept) VALUES (?, ?, ?, ?, 1, 1)",
  );
  const TOTAL = 20_000;
  for (let i = 0; i < TOTAL; i++) {
    const id = `bench20k-${String(i).padStart(5, "0")}`;
    const word = i % 200 === 0 ? "harbor" : `topic${i % 100}`;
    const text = `memory entry ${word} shard${i} value`;
    const prov = JSON.stringify({ agent: "bench", harness: "b2", model: "local", host: "local", trust: "agent", opId: `op-${i}` });
    const evt = JSON.stringify({ format: 1, kind: "note", seq: i + 1, memoryId: id, scope, principalId: "uid-0", pinned: i < 5, revision: { number: 1, text, at: now, provenance: JSON.parse(prov) } });
    insEvt.run(id, scope, evt);
    const pos = insMem.get(id, scope, i + 1, i < 5 ? 1 : 0, now, text, now, prov).position;
    insDoc.run(pos, id, scope, i + 1);
    for (const term of ["memory", "entry", word, `shard${i}`]) {
      insPost.run(scope, 0, term, pos);
      insPost.run(scope, 1, term, pos);
    }
  }
  db.prepare("INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?, ?, ?, ?)").run(scope, TOTAL, TOTAL * 4, TOTAL * 4);
  db.exec("COMMIT");
  db.close();

  const warmRes = spawnSync(bloodBin, ["--bench-find", "harbor", "100"], { env, encoding: "utf8" });
  if (warmRes.status !== 0) throw new Error(`warm bench failed: ${warmRes.stdout} ${warmRes.stderr}`);
  const warm = JSON.parse(warmRes.stdout);

  const coldBloodFind = measureCold(bloodBin, ["find", "harbor"], env, 25);
  const coldTsFind = measureCold(tsBin, ["find", "harbor", "--json"], env, 25);

  console.log(JSON.stringify({ corpus: TOTAL, warmBloodFindMs: warm, coldBloodFindMs: coldBloodFind, coldTsFindMs: coldTsFind }, null, 2));

  const md = [
    "# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)",
    "",
    "| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |",
    "| --- | --- | ---: | ---: | ---: | ---: | ---: |",
    `| Warm \`find harbor\` | \`relembra-blood\` (posting index) | ${warm.runs} | ${warm.minMs} | ${warm.medianMs} | ${warm.p95Ms} | ${warm.maxMs} |`,
    `| Cold \`find harbor\` | \`relembra-blood\` (release) | 25 | ${coldBloodFind.min} | ${coldBloodFind.median} | ${coldBloodFind.p95} | ${coldBloodFind.max} |`,
    `| Cold \`find harbor\` | \`relembra\` (Bun AOT) | 25 | ${coldTsFind.min} | ${coldTsFind.median} | ${coldTsFind.p95} | ${coldTsFind.max} |`,
    "",
    `Target warm \`find\` p95 <= 50 ms: **${warm.p95Ms <= 50 ? "PASS" : "FAIL"}** (${warm.p95Ms} ms).`,
    "",
  ].join("\n");
  writeFileSync(join(root, "BENCHMARK-B2.md"), md, "utf8");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
