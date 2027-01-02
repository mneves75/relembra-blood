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
function mcp(bin: string) {
  const calls = [
    { name: "find", arguments: { query: "signal", budget: 205 } },
    { name: "brief", arguments: { topic: "signal" } },
    { name: "wake", arguments: { budget: 220 } },
  ];
  const messages = [
    { id: 1, method: "initialize", params: { protocolVersion: "2025-11-25", capabilities: {}, clientInfo: { name: "context", version: "1" } } },
    { method: "notifications/initialized", params: {} },
    ...calls.map((params, i) => ({ id: i + 2, method: "tools/call", params })),
  ].map((r) => JSON.stringify({ jsonrpc: "2.0", ...r })).join("\n");
  const replies = run(bin, ["mcp"], messages + "\n").trim().split("\n").map((line) => JSON.parse(line));
  return calls.map((call, i) => {
    const reply = replies.find((r) => r.id === i + 2)?.result;
    assert.ok(reply?.content[0].text.startsWith("<" + call.name + ">\n"));
    return reply;
  });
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
  assert.deepEqual(mcp(native), mcp(ts));
  env.RELEMBRA_SCOPE = "global";
  json(ts, ["note", "global fact", "--pin"]);
  env.RELEMBRA_SCOPE = "project";
  env.RELEMBRA_GLOBAL_SCOPE = "global";
  compare("wake", "--budget", "560");
  compare("wake", "--budget", "29");
  json(ts, ["note", "oldest pinned row", "--pin"]);
  for (let i = 0; i < 51; i++) json(native, ["note", "dense row " + i]);
  assert.equal(compare("brief", "dense").memoryIds.length, 51);
  env.RELEMBRA_GLOBAL_SCOPE = "";
  // Exercise the bounded scan with an older pinned row and a changed sequence.
  json(ts, ["supersede", first, "updated row outside the recent window"]);
  for (const budget of [80, 180, 320]) compare("wake", "--budget", String(budget));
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
  bad(summary);
  for (let i = 0; i < 4; i++) json(ts, ["note", "orion"]);
  // The summary covers a hit that is now outside the ranked prefix.
  bad(summary);
  const other = json(ts, ["note", "jupiter"]).memory.id;
  const unrelated = json(ts, ["summarize", "independent", "--of", other + "@1"]).memory.id;
  bad("", unrelated);
  bad(target, other);
  bad(target);
  compare("brief", "aggregate");
  console.log("Context parity:", comparisons, "CLI renderings, 5 metadata refusals and 3 MCP calls");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
