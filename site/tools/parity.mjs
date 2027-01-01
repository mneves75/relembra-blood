// Checks that the Rust benchmark build does the same work as the released binary.
//
//   node site/tools/parity.mjs /path/to/relembra-darwin-arm64 /path/to/relembra-rust-bench
//
// Both get the same synthetic notes, searches and wake-ups. Replies must be byte for byte equal
// (random ids and times masked when writing), and so must every row of the search index.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { cpSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";

const [reference, candidate] = process.argv.slice(2).map((p) => resolve(p));
const root = mkdtempSync(join(tmpdir(), "relembra-parity-"));

function start(bin, home, args) {
  const env = { HOME: root, PATH: "/usr/bin:/bin", RELEMBRA_HOME: home, RELEMBRA_SCOPE: "bench/synthetic" };
  const p = spawn(bin, args, { env, cwd: root, stdio: ["pipe", "pipe", "ignore"] });
  const done = new Promise((ok, bad) => {
    let out = "";
    p.stdout.setEncoding("utf8").on("data", (d) => (out += d));
    p.on("error", bad).on("close", (code) => ok({ code, out }));
  });
  return { stdin: p.stdin, done };
}

async function run(bin, home, args) {
  const p = start(bin, home, args);
  p.stdin.end();
  const { code, out } = await p.done;
  return `${code} ${out}`;
}

/** Sends every call in one MCP session and returns the replies, without the one to `initialize`. */
async function mcp(bin, home, calls) {
  const p = start(bin, home, ["mcp"]);
  const send = (id, method, params) => p.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id, method, params })}\n`);
  send(0, "initialize", { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: { name: "parity", version: "1" } });
  calls.forEach(([name, args], i) => send(i + 1, "tools/call", { name, arguments: args }));
  p.stdin.end();
  return (await p.done).out.trim().split("\n").slice(1);
}

/** Runs the job for every item, a few at a time. */
async function each(items, job) {
  const queue = items.values();
  await Promise.all(Array.from({ length: 4 }, async () => { for (const item of queue) await job(item); }));
}

let state = 20261231;
const below = (n) => ((state = (Math.imul(state, 1103515245) + 12345) >>> 0) >>> 8) % n;
const pick = (list) => list[below(list.length)];
const WORDS = "configurações produção deploy deploys migração migrações políticas policy caches cache status de da do não é the of and banco bancos canais papéis imagens flores luzes glass bus CAFÉ café Ações água 16 2026 x y a1 naïve ÿ Øre straße 東京 emoji🙂 to-do foo_bar e\u0301te res ses zes ns ies s ss us is teste testes mês meses país países".split(" ");
const text = (max) => Array.from({ length: 1 + below(max) }, () => pick(WORDS) + pick(["", "", "", ",", ".", "!", "'s", "/", "\t"])).join(" ");
const mask = (s) =>
  s
    .replace(/[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}/g, "ID")
    .replace(/\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z/g, "AT")
    .replace(/\b17\d{11}\b|\b18\d{11}\b/g, "AT");

/** Every table the two must fill alike, in full. */
function rows(home) {
  const db = new DatabaseSync(join(home, "relembra.db"), { readOnly: true });
  const tables = [
    "SELECT position, scope, seq, length_all, length_kept FROM term_docs ORDER BY position",
    "SELECT scope, form, term, position, count_all, count_kept FROM term_postings ORDER BY 1, 2, 3, 4",
    "SELECT scope, memories, length_all, length_kept FROM term_scopes",
    "SELECT position, seq, pinned, text, status FROM memories ORDER BY position",
    "SELECT seq, kind, scope FROM events ORDER BY seq",
  ].map((q) => db.prepare(q).all().map((r) => JSON.stringify(r)));
  db.close();
  return tables;
}

// Made-up text shaped like credentials, hidden characters and the 280-byte edge.
const B = "a1B2".repeat(10);
const AWS = `AKIA${"A1".repeat(8)}`;
const HARD = [
  "", " \t", "a\u202eb", "a\u200bb", "a\u00adb", "a\u0007b", "a\u2028b", "a\u0085b",
  "password=12345678", "password=1234567", "x_token: 'abcdefgh ijk'", "pwd = <placeholder>", "pwd = ${ABCDEFGH}",
  "pwd={{ secret }}", "é=password=abcdefghi", "my-secret:abcdefgh", "token :abcdefgh", '"api_key": "abcdefgh"',
  "secret==abcdefgh", "https://u:p@h", "https://u@h:1/", "a://b:c d@e",
  AWS, `${AWS}Q`, `x${AWS}`,
  `sk-${B}`, `ask-${B}`, `-sk-${B}`, `Bearer ${B}`, `npm_${B}`, "eyJabcdefghijkl", "eyJabcdefghijk",
  "-----BEGIN RSA PRIVATE KEY-----", "x".repeat(280), "x".repeat(281), "é".repeat(140), "é".repeat(141),
  "y".repeat(127), "y".repeat(128), "y".repeat(200),
];

try {
  const [a, b] = ["a", "b"].map((name) => join(root, name));
  await Promise.all([a, b].map((home) => run(reference, home, ["init"])));

  // Writing: the same replies, refusals and index rows, replays of one key included.
  const writes = HARD.map((t) => ["note", { text: t }]);
  for (let i = 0; i < 2500; i++) {
    writes.push(["note", {
      text: text(14),
      pin: below(40) === 0,
      ...(below(15) === 0 ? { trust: "untrusted" } : {}),
      ...(below(20) === 0 ? { source: "s" } : {}),
      ...(below(10) === 0 ? { idempotencyKey: `key-${below(40)}` } : {}),
    }]);
  }
  writes.push(...[0, 0, 1].map((i) => ["note", { text: `replayed ${i}`, idempotencyKey: "replay" }]));
  const [wroteA, wroteB] = await Promise.all([mcp(reference, a, writes), mcp(candidate, b, writes)]);
  assert.equal(wroteA.length, writes.length);
  assert.deepEqual(wroteB.map(mask), wroteA.map(mask));
  const id = (reply) => /[0-9a-f]{8}-[0-9a-f-]{27}/.exec(reply)?.[0];
  for (const wrote of [wroteA, wroteB]) assert.equal(id(wrote.at(-2)), id(wrote.at(-3)), "a replay returns the first memory");

  const cli = [
    ["note", "--op-id", "one", "cli text"],
    ["note", "--op-id", "one", "cli text"],
    ["note", "--op-id", "one", "other", "--json"],
    ["note", "--op-id", "two", "--pin", "cli text", "--json"],
  ];
  for (const args of cli) assert.equal(mask(await run(candidate, b, args)), mask(await run(reference, a, args)), args.join(" "));
  const [rowsA, rowsB] = [rows(a), rows(b)];
  assert.deepEqual(rowsB, rowsA);
  // Each accepts what the other wrote.
  const counts = (reply) => {
    const { events, memories } = JSON.parse(reply.slice(2)).data;
    return { events, memories };
  };
  assert.deepEqual(counts(await run(reference, b, ["check", "--json"])), counts(await run(candidate, a, ["check", "--json"])));

  // Reading copies of one store: the same bytes.
  const [readA, readB] = ["ra", "rb"].map((name) => join(root, name));
  for (const home of [readA, readB]) cpSync(a, home, { recursive: true });
  const finds = Array.from({ length: 800 }, () => ["find", ...(below(3) ? [] : ["--limit", String(1 + below(100))]), ...(below(5) ? ["--json"] : []), "--", text(5)]);
  const wakes = Array.from({ length: 240 }, (_, i) => ["wake", "--budget", String(i < 60 ? 1 + i * 7 : 1 + below(400_000)), ...(below(2) ? ["--json"] : [])]);
  let hits = 0;
  let indexed = 0;
  await each([...finds, ...wakes], async (args) => {
    const [want, got] = await Promise.all([run(reference, readA, args), run(candidate, readB, args)]);
    assert.equal(got, want, args.join(" "));
    if (args[0] === "find") hits += /<memory|"memory":/.test(want);
    else indexed += want.includes("<index");
  });
  const calls = Array.from({ length: 600 }, () => below(4)
    ? ["find", { query: text(4), ...(below(2) ? { budget: 1 + below(3000) } : {}), ...(below(2) ? { limit: 1 + below(100) } : {}) }]
    : ["wake", { budget: 1 + below(20_000) }]);
  const [saidA, saidB] = await Promise.all([mcp(reference, readA, calls), mcp(candidate, readB, calls)]);
  assert.equal(saidA.length, calls.length);
  assert.deepEqual(saidB, saidA);

  const refused = wroteA.filter((l) => l.includes('"isError":true')).length;
  const reached = `${writes.length} notes (${refused} refused), ${rowsA[1].length} index rows, ${finds.length} searches (${hits} with hits), ${wakes.length} wake-ups (${indexed} with index lines), ${calls.length} MCP reads`;
  assert.ok(refused > 15 && hits > 400 && indexed > 50, `too few cases reached: ${reached}`);
  console.log(`equal: ${reached}`);
} finally {
  rmSync(root, { recursive: true, force: true });
}
