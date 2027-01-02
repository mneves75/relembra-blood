// Compare public renderings on one synthetic store, including ids carried by each frame.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { Database } from "bun:sqlite";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const ts = process.env.TS_BIN ?? resolve(process.env.TS_ROOT ?? resolve(import.meta.dir, "../../relembra"), "bin/relembra");
const native = process.env.RELEMBRA_BINARY ?? resolve(import.meta.dir, "../bin/relembra");
const dir = mkdtempSync(join(tmpdir(), "rb-context-"));
const env = { HOME: dir, PATH: process.env.PATH, RELEMBRA_HOME: join(dir, "store"),
  RELEMBRA_SCOPE: "project", RELEMBRA_GLOBAL_SCOPE: "" };
const run = (bin: string, args: string[], input = "") =>
  execFileSync(bin, args, { cwd: dir, env, input, encoding: "utf8" });
const json = (bin: string, args: string[]) => JSON.parse(run(bin, [...args, "--json"])).data;
let comparisons = 0;
function compare(...args: string[]) {
  const expected = json(ts, args);
  assert.deepEqual(json(native, args), expected, args.join(" "));
  comparisons++;
  return expected;
}
let mcpCalls = 0;
function compareMcp(calls: { name: string; arguments: Record<string, unknown> }[]) {
  const messages = [
    { id: 1, method: "initialize", params: { protocolVersion: "2025-11-25", capabilities: {}, clientInfo: { name: "context", version: "1" } } },
    { method: "notifications/initialized", params: {} },
    ...calls.map((params, i) => ({ id: i + 2, method: "tools/call", params })),
  ].map((r) => JSON.stringify({ jsonrpc: "2.0", ...r })).join("\n");
  const replies = (bin: string) => run(bin, ["mcp"], messages + "\n")
    .trim().split("\n").map((line) => JSON.parse(line)).filter((r) => r.id !== 1);
  const expected = replies(ts);
  assert.deepEqual(expected.map((r) => r.id), calls.map((_, i) => i + 2));
  assert.deepEqual(replies(native), expected);
  mcpCalls += calls.length;
  return expected;
}

try {
  json(ts, ["init"]);
  const first = json(ts, ["note", "signal first"]).memory.id;
  json(ts, ["note", "signal " + "y".repeat(240)]);
  // The newest equal-scoring hit is too long. The shorter hit must not jump over it.
  assert.deepEqual(compare("brief", "signal", "--budget", "205").memoryIds, []);
  assert.deepEqual(compare("wake", "--budget", "220").memoryIds, []);
  const source = ["--of", first + "@1"];
  json(ts, ["summarize", "low trust", ...source, "--trust", "untrusted"]);
  assert.ok(compare("pending").memories.some((m: { id: string }) => m.id === first));
  json(ts, ["summarize", "trusted", ...source]);
  assert.equal(compare("pending").memories.length, 1);
  assert.equal(compare("brief", "signal").memoryIds.length, 4);
  compare("wake");
  const calls = [
    { name: "find", arguments: { query: "signal", budget: 205 } },
    { name: "brief", arguments: { topic: "signal" } },
    { name: "wake", arguments: { budget: 220 } },
  ];
  compareMcp(calls).forEach((reply, i) =>
    assert.ok(reply.result.content[0].text.startsWith("<" + calls[i].name + ">\n")));
  env.RELEMBRA_SCOPE = "global";
  const otherScope = json(ts, ["note", "global fact", "--pin"]).memory.id;
  env.RELEMBRA_SCOPE = "project";
  env.RELEMBRA_GLOBAL_SCOPE = "global";
  compare("wake", "--budget", "560");
  compare("wake", "--budget", "29");
  json(ts, ["note", "oldest pinned row", "--pin"]);
  const weak = json(native, ["note", "dense"]).memory.id;
  for (let i = 1; i < 51; i++) json(native, ["note", "dense row " + i]);
  assert.equal(compare("brief", "dense").memoryIds.length, 51);
  // Grow the posting table with the first term and score the last query column.
  const wide = ["dense", ...Array.from({ length: 30 }, (_, i) => "miss" + i), "row"];
  compare("find", wide.join(" "), "--limit", "20");
  env.RELEMBRA_GLOBAL_SCOPE = "";
  // Exercise the bounded scan with an older pinned row and a changed sequence.
  json(ts, ["supersede", first, "updated row outside the recent window"]);
  for (const budget of [80, 180, 320]) compare("wake", "--budget", String(budget));
  // An untrusted window forces a full read, unless older trusted pins
  // already fill the budget. Only a full read sees this unsafe timestamp.
  const wakeDb = new Database(join(env.RELEMBRA_HOME, "relembra.db"));
  const wake = () => compareMcp([{ name: "wake", arguments: { budget: 80 } }])[0].result;
  try {
    // Only the integer 1 pins a row. A bad recent revision also skips the
    // tail scan, so its fallback never converts the older row's position.
    wakeDb.run("UPDATE memories SET pinned=2 WHERE id=?", [weak]);
    compare("wake", "--budget", "320");
    compare("pending");
    wakeDb.run("UPDATE memories SET pinned=1,position=-9007199254740992 WHERE id=?", [weak]);
    assert.equal(wake().content[0].text, "refused: invalid-argument");
    wakeDb.run("UPDATE memories SET revision_number=0 WHERE text='dense row 50'");
    const [fallback] = compareMcp([{ name: "wake", arguments: { budget: 80 } }]);
    assert.equal(fallback.error.data.code, "internal");
    wakeDb.run("UPDATE memories SET revision_number=1 WHERE text='dense row 50'");
    wakeDb.run("UPDATE memories SET pinned=0,position=(SELECT position FROM term_docs WHERE memory_id=?) WHERE id=?",
      [weak, weak]);
    // The second term lets the SQLite reader exclude the damaged row
    // after the first batch. A single term makes it a top candidate.
    wakeDb.run("UPDATE term_docs SET seq=9007199254740992 WHERE memory_id=?", [weak]);
    const [pruned, selected] = compareMcp(["dense row", "dense"].map(query =>
      ({ name: "find", arguments: { query, limit: 1 } })));
    assert.ok(pruned.result.content[0].text.startsWith("<find>"));
    assert.equal(selected.result.content[0].text, "refused: invalid-argument");
    wakeDb.run("UPDATE term_docs SET seq=(SELECT seq FROM memories WHERE id=?) WHERE memory_id=?", [weak, weak]);
    // Session precedes global even when its name sorts last. The first
    // batch of tied bounds is read before the stronger hit prunes the rest.
    env.RELEMBRA_GLOBAL_SCOPE = "project";
    env.RELEMBRA_SCOPE = "session";
    json(native, ["note", "dense lyra"]);
    const early = json(native, ["note", "dense"]).memory.id;
    for (let i = 1; i < 20; i++) json(native, ["note", "dense"]);
    wakeDb.run("UPDATE term_docs SET seq=9007199254740992 WHERE memory_id=?", [early]);
    const scoped = () => compareMcp([{ name: "find", arguments: { query: "dense lyra", limit: 1 } }])[0].result;
    assert.equal(scoped().content[0].text, "refused: invalid-argument");
    // The missing document still takes a slot. The 33rd posting stays
    // outside the first 32 and is pruned before its unsafe seq is read.
    wakeDb.run("UPDATE term_docs SET position=-position WHERE memory_id=?", [early]);
    const late = "(SELECT id FROM memories WHERE text='dense row 11')";
    wakeDb.run(`UPDATE term_docs SET seq=9007199254740992 WHERE memory_id=${late}`);
    assert.ok(scoped().content[0].text.startsWith("<find>"));
    wakeDb.run(`UPDATE term_docs SET seq=(SELECT seq FROM memories WHERE id=memory_id) WHERE memory_id=${late}`);
    // Without summaries, untrusted pins still follow ordinary trusted rows.
    // Sequence ties must be settled by ID before applying the byte budget.
    env.RELEMBRA_GLOBAL_SCOPE = "";
    wakeDb.run("UPDATE memories SET seq=10 WHERE scope='session'");
    wakeDb.run("UPDATE memories SET pinned=1,provenance=json_set(provenance,'$.trust','untrusted') WHERE id=?", [early]);
    assert.equal(compare("wake").memoryIds.at(-1), early);
    wakeDb.run("UPDATE memories SET revision_number=0 WHERE id=?", [early]);
    const [damaged] = compareMcp([{ name: "wake", arguments: { budget: 80 } }]);
    assert.equal(damaged.error.data.code, "internal");
    env.RELEMBRA_SCOPE = "project";
    wakeDb.run("UPDATE memories SET noted_at=9007199254740992 WHERE id=?", [weak]);
    wakeDb.run("UPDATE memories SET provenance=json_set(provenance,'$.trust','untrusted') WHERE scope=?", [env.RELEMBRA_SCOPE]);
    assert.equal(wake().content[0].text, "refused: invalid-argument");
    wakeDb.run(`UPDATE memories SET pinned=1, provenance=json_set(provenance,'$.trust','agent')
      WHERE text IN ('dense row 1','dense row 2','dense row 3','dense row 4','dense row 5')`);
    assert.ok(wake().content[0].text.startsWith("<wake>"));
  } finally {
    wakeDb.close();
  }
  // An overflow ends rendering, but a bad revision in a later hit or a
  // covering summary must still fail the entire brief.
  env.RELEMBRA_SCOPE = "metadata";
  const target = json(ts, ["note", "orion " + "x".repeat(220)]).memory.id;
  const summary = json(ts, ["summarize", "aggregate", "--of", target + "@1"]).memory.id;
  const args = ["brief", "orion", "--budget", "145"];
  assert.deepEqual(compare(...args).memoryIds, []);
  const bad = (id: string, unsafeId = "") => {
    const db = new Database(join(env.RELEMBRA_HOME, "relembra.db"));
    try {
      db.run(`UPDATE memories SET revised_at = CASE
        WHEN id = ? THEN 9000000000000000 WHEN id = ? THEN 9007199254740992 ELSE noted_at END
        WHERE scope = ?`, [id, unsafeId, env.RELEMBRA_SCOPE]);
    } finally {
      db.close();
    }
    const results = [ts, native].map((bin) =>
      spawnSync(bin, [...args, "--json"], { cwd: dir, env, encoding: "utf8" }));
    assert.equal(results[0].status, unsafeId ? 2 : 3);
    assert.equal(results[1].status, results[0].status, "invalid metadata after overflow");
    assert.deepEqual(JSON.parse(results[1].stdout), JSON.parse(results[0].stdout));
  };
  const ranked = (query: string) => compareMcp([
    { name: "brief", arguments: { topic: "orion", budget: 145 } },
    { name: "find", arguments: { query } },
  ]);
  bad(summary);
  for (let i = 0; i < 4; i++) json(ts, ["note", "orion"]);
  // The summary covers a hit that is now outside the ranked prefix.
  bad(summary);
  for (const reply of ranked("aggregate")) assert.equal(reply.error.data.code, "internal");
  // The renderer checks metadata before rejecting an undersized frame.
  for (const reply of compareMcp([
    { name: "brief", arguments: { topic: "orion", budget: 1 } },
    { name: "find", arguments: { query: "aggregate", budget: 1 } },
    { name: "wake", arguments: { budget: 1 } },
  ])) assert.equal(reply.error.data.code, "internal");
  const other = json(ts, ["note", "jupiter"]).memory.id;
  const unrelated = json(ts, ["summarize", "independent", "--of", other + "@1"]).memory.id;
  bad("", unrelated);
  // A driver range error is a tool refusal, even in the same RPC session.
  for (const reply of ranked("independent")) assert.equal(reply.result.content[0].text, "refused: invalid-argument");
  bad(target, other);
  bad(target);
  compare("brief", "aggregate");
  // Neither damaged row is loaded by the bounded brief. Full reads must refuse them.
  const db = new Database(join(env.RELEMBRA_HOME, "relembra.db"));
  try {
    db.run("UPDATE memories SET revised_at=noted_at,seq=9007199254740992 WHERE id=?", [target]);
    db.run("UPDATE memories SET noted_at=9007199254740992 WHERE id=?", [summary]);
  } finally {
    db.close();
  }
  const [bounded, ...refused] = compareMcp([
    { name: "brief", arguments: { topic: "orion", budget: 145 } },
    { name: "find", arguments: { query: "aggregate" } },
    { name: "find", arguments: { query: target } },
    { name: "wake", arguments: {} },
  ]);
  assert.ok(bounded.result.content[0].text.startsWith("<brief>"));
  for (const reply of refused) assert.equal(reply.result.content[0].text, "refused: invalid-argument");
  // Exact lookups convert stored integers before checking scope or status.
  // Only indexed lookups and wake read the SQLite position.
  env.RELEMBRA_SCOPE = "lookup";
  const retired = json(ts, ["note", "original"]).memory.id;
  json(ts, ["supersede", retired, "replacement"]);
  const live = json(ts, ["note", "capella"]).memory.id;
  const store = new Database(join(env.RELEMBRA_HOME, "relembra.db"));
  try {
    store.run("UPDATE memories SET noted_at=9007199254740992 WHERE id IN (?,?)", [retired, otherScope]);
    store.run("INSERT INTO tombstones(id,scope,seq) VALUES ('removed','lookup',9007199254740992)");
    for (const table of ["term_postings", "term_docs", "memories"]) {
      store.run(`UPDATE ${table} SET position=9007199254740992
        WHERE position=(SELECT position FROM memories WHERE id=?)`, [live]);
    }
  } finally {
    store.close();
  }
  const [exact, ...rangeErrors] = compareMcp([
    ...[live, retired, otherScope, "removed", "capella"].map(query => ({ name: "find", arguments: { query } })),
    { name: "wake", arguments: {} },
    { name: "brief", arguments: { topic: "capella" } },
  ]);
  assert.ok(exact.result.content[0].text.includes(live));
  for (const reply of rangeErrors) assert.equal(reply.result.content[0].text, "refused: invalid-argument");
  console.log("Context parity:", comparisons, "CLI renderings, 5 metadata refusals and", mcpCalls, "MCP calls");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
