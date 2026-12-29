import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";

const root = resolve(import.meta.dirname, "..");
const bloodBin = join(root, "bin", "relembra");
const tsBin = resolve(root, "..", "relembra", "bin", "relembra");
const scope = "b0/bench";
const dir = mkdtempSync(join(tmpdir(), "rb-bench-"));

function stats(samples) {
  const s = [...samples].sort((a, b) => a - b);
  const p95Idx = Math.min(s.length - 1, Math.floor(s.length * 0.95));
  const mid = s[Math.floor(s.length / 2)];
  return {
    min: Number(s[0].toFixed(2)),
    median: Number(mid.toFixed(2)),
    p95: Number(s[p95Idx].toFixed(2)),
    max: Number(s[s.length - 1].toFixed(2)),
  };
}

function measure(cmd, args, env, runs = 25) {
  const out = [];
  for (let i = 0; i < runs; i++) {
    const t0 = performance.now();
    const res = spawnSync(cmd, args, { env, encoding: "utf8" });
    const dt = performance.now() - t0;
    if (res.status !== 0) {
      throw new Error(`${cmd} ${args.join(" ")} failed (${res.status}): ${res.stdout} ${res.stderr}`);
    }
    out.push(dt);
  }
  return stats(out);
}

try {
  const env = { ...process.env, RELEMBRA_HOME: dir, RELEMBRA_SCOPE: scope };
  if (spawnSync(tsBin, ["init"], { env }).status !== 0) throw new Error("init failed");

  // Seed 1,000 live memories directly via SQLite matching Schema 6 term index.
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
  for (let i = 0; i < 1000; i++) {
    const id = `bench-mem-${String(i).padStart(4, "0")}`;
    const word = i % 20 === 0 ? "harbor" : `topic${i % 50}`;
    const text = `memory entry ${word} shard${i} value`;
    const prov = JSON.stringify({ agent: "bench", harness: "b0", model: "local", host: "local", trust: "agent", opId: `op-${i}` });
    const evt = JSON.stringify({ format: 1, kind: "note", seq: i + 1, memoryId: id, scope, principalId: "uid-0", pinned: i < 5, revision: { number: 1, text, at: now, provenance: JSON.parse(prov) } });
    insEvt.run(id, scope, evt);
    const seq = i + 1;
    const pos = insMem.get(id, scope, seq, i < 5 ? 1 : 0, now, text, now, prov).position;
    insDoc.run(pos, id, scope, seq);
    for (const term of ["memory", "entry", word, `shard${i}`]) {
      insPost.run(scope, 0, term, pos);
      insPost.run(scope, 1, term, pos);
    }
  }
  db.prepare("INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?, 1000, 4000, 4000)").run(scope);
  db.exec("COMMIT");
  db.close();

  const bloodWake = measure(bloodBin, ["wake"], env, 25);
  const tsWake = measure(tsBin, ["wake", "--json"], env, 25);
  const bloodFind = measure(bloodBin, ["find", "harbor"], env, 25);
  const tsFind = measure(tsBin, ["find", "harbor", "--json"], env, 25);

  const report = {
    corpus: 1000,
    runsPerCommand: 25,
    bloodWakeMs: bloodWake,
    tsWakeMs: tsWake,
    bloodFindMs: bloodFind,
    tsFindMs: tsFind,
  };
  console.log(JSON.stringify(report, null, 2));

  const md = [
    "# Phase B0 Cold-Start Benchmark (1,000-memory Schema 6 DB, 25 runs)",
    "",
    "| Command | Runtime | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |",
    "| --- | --- | ---: | ---: | ---: | ---: |",
    `| \`wake\` | \`relembra-blood\` (release) | ${bloodWake.min} | ${bloodWake.median} | ${bloodWake.p95} | ${bloodWake.max} |`,
    `| \`wake\` | \`relembra\` (Bun AOT) | ${tsWake.min} | ${tsWake.median} | ${tsWake.p95} | ${tsWake.max} |`,
    `| \`find harbor\` | \`relembra-blood\` (release) | ${bloodFind.min} | ${bloodFind.median} | ${bloodFind.p95} | ${bloodFind.max} |`,
    `| \`find harbor\` | \`relembra\` (Bun AOT) | ${tsFind.min} | ${tsFind.median} | ${tsFind.p95} | ${tsFind.max} |`,
    "",
  ].join("\n");
  writeFileSync(join(root, "BENCHMARK-B0.md"), md, "utf8");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
