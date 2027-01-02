import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const tsRoot = resolve(process.env.TS_ROOT ?? resolve(import.meta.dir, "../../relembra"));
const { findGuardViolation } = await import(resolve(tsRoot, "src/guard.ts"));
const { documentTerms } = await import(resolve(tsRoot, "src/ranking.ts"));
const { createRelembra } = await import(resolve(tsRoot, "src/relembra.ts"));
import { Database } from "bun:sqlite";
const { openSqliteStore } = await import(resolve(tsRoot, "src/sqlite/index.ts"));

const root = resolve(import.meta.dirname, "..");
const bloodBin = process.env.RELEMBRA_BINARY ?? join(root, "bin", "relembra");
const tsBin = process.env.TS_BIN ?? resolve(tsRoot, "bin/relembra");
if (!existsSync(tsBin)) throw Error("Set TS_BIN to the reference TypeScript CLI");
const version = spawnSync(tsBin, ["--version"], { encoding: "utf8" });
const help = spawnSync(tsBin, ["--help"], { encoding: "utf8" });
if (version.status !== 0 || version.stdout.trim() !== "relembra 1.0.0-beta.23" ||
    help.status !== 0 || !help.stdout.includes("relembra audit")) {
  throw Error("Set TS_BIN to the TypeScript CLI built from v1.0.0-beta.23 sources");

}
const dir = mkdtempSync(join(tmpdir(), "rb-diff-"));

try {
  // 1. Differential guard parity
  const ghToken = ["ghp_", "0123456789abcdefghijklmnopqrstuvwxyz"].join("");
  const pwKey = "password";
  const guardCases = [
    "PostgreSQL pool size is 16",
    "   ",
    "line1\nline2",
    "bidi\u202echar",
    "zero\u200bwidth",
    `token ${ghToken}`,
    ...[..."abposr"].flatMap((kind) =>
      [9, 10].map((length) => ["xox", kind, "-", "1".repeat(length)].join(""))),
    `${pwKey}=supersecret123`,
    `${pwKey}=\${DB_PASSWORD}`,
    "Configurações de produção atualizadas",
    "team 👨‍👩‍👧‍👦 1️⃣ ❤️",
    "field\tseparator",
    "password=alphabetical",
    ghToken.slice(0, 10) + "\u0301" + ghToken.slice(10),
    "visible\u034fhidden",
    "x".repeat(281),
  ];
  let guardChecks = 0;
  for (const text of guardCases) {
    const tsRule = findGuardViolation(text, 280) ?? null;
    const proc = spawnSync(bloodBin, ["--guard-check", text], { encoding: "utf8" });
    if (proc.status !== 0) throw new Error(`blood guard failed: ${proc.stderr}`);
    const bloodRule = JSON.parse(proc.stdout).violation ?? null;
    if (tsRule !== bloodRule) {
      throw new Error(`guard mismatch at case ${guardChecks + 1}: ts=${tsRule} blood=${bloodRule}`);
    }
    guardChecks++;
  }

  // 2. Differential ranking, pt-BR folding, CaMeL XML rendering & JSONL export parity
  const scope = "diff/parity";
  const env = { ...process.env, RELEMBRA_HOME: dir, RELEMBRA_SCOPE: scope, RELEMBRA_GLOBAL_SCOPE: "" };
  if (spawnSync(tsBin, ["init"], { env }).status !== 0) throw new Error("ts init failed");

  const corpus = [
    "Configurações de produção usam pool de 16 conexões",
    "Políticas de retenção mantêm logs por 30 dias",
    "Deploy uses immutable release digests with SHA-256",
    "Never disable foreign_keys or secure_delete in SQLite",
    "O cache guarda resultados por cinco minutos em memória",
    'Check <tag> & "q" 東京 ΣΟΣ Straße ١ कक्षा 한글 👨‍👩‍👧‍👦 1️⃣ ❤️',
    "Café cafe\u0301 ﬁle ＦＩＬＥ １２３ 𐐀𐐁 ǅungla Øresund",
    "x".repeat(160) + "y",
    "articles article articles the and",
  ];
  let firstId = "";
  for (const [i, text] of corpus.entries()) {
    const writer = i < 5 ? tsBin : bloodBin;
    const res = spawnSync(writer, ["note", text, "--json"], { env, encoding: "utf8" });
    if (res.status !== 0) throw new Error(`note failed: ${res.stdout} ${res.stderr}`);
    const id = JSON.parse(res.stdout).data.memory.id;
    if (!i) firstId = id;
    const db = new Database(join(dir, "relembra.db"), { readwrite: true, create: false });
    try {
      const terms = documentTerms(text);
      const rows = db.query("SELECT form, term, count_all, count_kept FROM term_postings JOIN term_docs USING(position, scope) WHERE memory_id = ?").values(id);
      const expected = [terms.exact, terms.stems].flatMap((counts, form) =>
        [...counts].map(([term, count]) => [form, term, count.all, count.kept]));
      assert.deepEqual(rows.sort(), expected.sort(), `indexed terms for corpus row ${i}`);
    } finally {
      db.close();
    }
  }

  const queries = [
    "\u3000" + firstId + "\u00a0",
    "configuracoes producao",
    "politicas retencao",
    "immutable digests",
    "sqlite secure_delete",
    "cache memoria",
    "tag",
    "東京 ΣΟΣ Straße",
    "١ कक्षा 한글",
    "café file 123 𐐨𐐩 Dzungla Øresund",
    "x".repeat(160) + "z",
    "x".repeat(160) + "y",
    "article articles article",
    "the and",
    "missingterm",
    "???",
  ];
  let queryChecks = 0;
  for (const q of queries) {
    const tsOut = spawnSync(tsBin, ["find", q, "--json"], { env, encoding: "utf8" });
    const tsPlain = spawnSync(tsBin, ["find", q], { env, encoding: "utf8" });
    const bloodOut = spawnSync(bloodBin, ["find", q, "--json"], { env, encoding: "utf8" });
    const bloodPlain = spawnSync(bloodBin, ["find", q], { env, encoding: "utf8" });
    if (tsOut.status !== 0 || tsPlain.status !== 0 || bloodOut.status !== 0 || bloodPlain.status !== 0) {
      throw new Error(`find failed for ${q}: ts=${tsOut.status} blood=${bloodOut.status} err=${bloodOut.stderr}`);
    }
    assert.equal(bloodOut.stdout, tsOut.stdout, `serialized find response for ${q}`);
    const bloodJson = JSON.parse(bloodOut.stdout);
    assert.equal(bloodPlain.stdout, tsPlain.stdout, `rendered find response for ${q}`);
    if (q === "tag") {
      assert.equal(bloodJson.data.results.length, 1);
      assert.ok(bloodPlain.stdout.includes("Check &lt;tag&gt; &amp; &quot;q&quot;"));
    }
    queryChecks++;
  }

  for (const size of [128, 129]) {
    const args = ["zoom", "z".repeat(size), "--json"];
    const ts = spawnSync(tsBin, args, { env, encoding: "utf8" });
    const native = spawnSync(bloodBin, args, { env, encoding: "utf8" });
    assert.equal(native.status, ts.status);
    assert.deepEqual(JSON.parse(native.stdout), JSON.parse(ts.stdout));
  }

  // 3. Verify wake byte-parity on same Schema 6 store
  const tsWake = JSON.parse(spawnSync(tsBin, ["wake", "--json"], { env, encoding: "utf8" }).stdout).data.text;
  const bloodWake = JSON.parse(spawnSync(bloodBin, ["wake", "--json"], { env, encoding: "utf8" }).stdout).data.text;
  if (tsWake !== bloodWake) {
    throw new Error(`wake mismatch:\nTS:\n${tsWake}\nBLOOD:\n${bloodWake}`);
  }

  // 4. Verify JSONL export header & line-by-line parity
  const tsExpRaw = spawnSync(tsBin, ["export"], { env, encoding: "utf8" }).stdout.trim().split("\n");
  const bloodExpRaw = spawnSync(bloodBin, ["export"], { env, encoding: "utf8" }).stdout.trim().split("\n");
  const tsHdr = JSON.parse(tsExpRaw[0] as string);
  const bloodHdr = JSON.parse(bloodExpRaw[0] as string);
  if (
    tsHdr.export !== "relembra" ||
    bloodHdr.export !== "relembra" ||
    tsHdr.format !== bloodHdr.format ||
    JSON.stringify(tsHdr.scopes) !== JSON.stringify(bloodHdr.scopes)
  ) {
    throw new Error(`export header mismatch: ts=${tsExpRaw[0]} blood=${bloodExpRaw[0]}`);
  }
  const tsExp = tsExpRaw.slice(1);
  const bloodExp = bloodExpRaw.slice(1);
  if (tsExp.length !== bloodExp.length || tsExp.length !== corpus.length) {
    throw new Error(`export line count mismatch: ts=${tsExp.length} blood=${bloodExp.length}`);
  }
  for (let i = 0; i < tsExp.length; i++) {
    const tObj = JSON.parse(tsExp[i] as string);
    const bObj = JSON.parse(bloodExp[i] as string);
    if (tObj.seq !== bObj.seq || tObj.memoryId !== bObj.memoryId || tObj.revision?.text !== bObj.revision?.text) {
      throw new Error(`export record ${i} mismatch`);
    }
  }

  // 5. Blood export -> real TS relembra import (including mixed TS + Blood events)
  const bNote = spawnSync(bloodBin, ["note", "BloodWrittenExport canary_export_331", "--json"], {
    env,
    encoding: "utf8",
  });
  if (bNote.status !== 0) throw new Error(`blood note for export failed: ${bNote.stdout} ${bNote.stderr}`);
  const expProc = spawnSync(bloodBin, ["export"], { env, encoding: "utf8" });
  if (expProc.status !== 0) throw new Error(`blood export failed: ${expProc.stderr}`);
  const expLines = expProc.stdout.trim().split("\n");
  const header = JSON.parse(expLines[0] as string);
  if (header.export !== "relembra" || !Array.isArray(header.scopes) || header.scopes[0] !== scope) {
    throw new Error(`invalid Blood export header: ${expLines[0]}`);
  }
  for (let i = 1; i < expLines.length; i++) {
    const evt = JSON.parse(expLines[i] as string);
    if (typeof evt.seq !== "number") {
      throw new Error(`export line ${i + 1} missing seq: ${expLines[i]}`);
    }
  }
  const expPath = join(dir, "blood-export.jsonl");
  writeFileSync(expPath, expProc.stdout, "utf8");
  const importDir = join(dir, "ts-imported");
  mkdirSync(importDir, { recursive: true, mode: 0o700 });
  const importEnv = {
    ...process.env,
    RELEMBRA_HOME: importDir,
    RELEMBRA_SCOPE: scope,
    RELEMBRA_GLOBAL_SCOPE: "",
  };
  if (spawnSync(tsBin, ["init"], { env: importEnv }).status !== 0) {
    throw new Error("ts init importDir failed");
  }
  const impProc = spawnSync(tsBin, ["import", expPath, "--json"], { env: importEnv, encoding: "utf8" });
  if (impProc.status !== 0) {
    throw new Error(`ts import of Blood export failed (${impProc.status}): ${impProc.stdout} ${impProc.stderr}`);
  }
  const impFindBlood = spawnSync(tsBin, ["find", "canary_export_331", "--json"], { env: importEnv, encoding: "utf8" });
  const impFindTs = spawnSync(tsBin, ["find", "configuracoes producao", "--json"], { env: importEnv, encoding: "utf8" });
  if (!impFindBlood.stdout.includes("canary_export_331") || !impFindTs.stdout.includes("Configurações de produção")) {
    throw new Error(`TS import did not index Blood-exported memories:\n${impFindBlood.stdout}\n${impFindTs.stdout}`);
  }

  // 6. Dual-era MCP stdio E2E (10 CLI_TOOL_MANIFEST tools + security checks)
  const mcpDir = join(dir, "mcp-store");
  mkdirSync(mcpDir, { recursive: true, mode: 0o700 });
  const mcpEnv = { ...process.env, RELEMBRA_HOME: mcpDir, RELEMBRA_SCOPE: scope, RELEMBRA_GLOBAL_SCOPE: "" };
  if (spawnSync(bloodBin, ["init"], { env: mcpEnv }).status !== 0) {
    throw new Error("blood init mcpDir failed");
  }
  const ownerStore = openSqliteStore({ path: join(mcpDir, "relembra.db") });
  const ownerMem = createRelembra({
    store: ownerStore,
    policy: () => ({
      id: "owner",
      readable: [scope],
      writable: [scope],
      promotable: [],
      owned: [scope],
      trustCeiling: "owner" as const,
    }),
  });
  const ownerNote = await ownerMem.note(null, {
    scope,
    text: "Owner policy sentinel_owner_404",
    provenance: { agent: "a", harness: "h", model: "m", host: "local", trust: "owner" },
  });
  await ownerStore.close();
  const ownerId = ownerNote.id;

  const oversized = spawnSync(bloodBin, ["mcp"], {
    input: "x".repeat(1048577) + "\n!oversized\n", env: mcpEnv, encoding: "utf8",
  });
  const faults = oversized.stdout.trim().split("\n").map(line => JSON.parse(line).error);
  if (faults.length !== 2 || faults[0]?.message !== "Message too large" ||
      faults[0]?.data?.maxBytes !== 1048576 || faults[1]?.code !== -32700)
    throw Error("MCP framing should reject one oversized line and parse the following line normally");

  const expectedTools = [
    "note",
    "find",
    "brief",
    "wake",
    "retract",
    "supersede",
    "handoff_save",
    "handoff_resume",
    "handoff_take",
    "handoff_done",
  ];
  const modernMeta = {
    "io.modelcontextprotocol/protocolVersion": "2026-07-28",
    "io.modelcontextprotocol/clientCapabilities": {},
  };

  // 6a. Modern 2026-07-28 server/discover
  const modProc = spawnSync(
    bloodBin,
    ["mcp"],
    {
      input:
        [
          JSON.stringify({ jsonrpc: "2.0", id: 1, method: "server/discover", params: { _meta: modernMeta } }),
          JSON.stringify({ jsonrpc: "2.0", id: 2, method: "tools/list", params: { _meta: modernMeta } }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 3,
            method: "tools/call",
            params: {
              _meta: modernMeta,
              name: "note",
              arguments: { text: "MCP modern note sentinel_mod_111", idempotencyKey: "k-mod-1" },
            },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 4,
            method: "tools/call",
            params: {
              _meta: modernMeta,
              name: "note",
              arguments: { text: "MCP modern note sentinel_mod_111", idempotencyKey: "k-mod-1" },
            },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 5,
            method: "tools/call",
            params: { _meta: modernMeta, name: "note", arguments: { text: "bad", extraKey: 1 } },
          }),
          ...[["find", {query: ownerId}], ["find", {query: "!!!"}], ["brief", {topic: "!!!"}],
              ["find", {query: "ã".repeat(675)}], ["find", {query: "🙂".repeat(600)}],
              ["note", {text:"Unicode key", idempotencyKey:"á".repeat(253)}],
              ["handoff_take", {revision:7}]].map(
            ([name, args], i) => JSON.stringify({jsonrpc:"2.0", id: i + 6, method:"tools/call",
              params:{_meta: modernMeta, name, arguments: args}})),
        ].join("\n") + "\n",
      env: mcpEnv,
      encoding: "utf8",
    },
  );
  if (modProc.status !== 0) throw new Error(`modern mcp failed: ${modProc.stderr}`);
  const modMap = new Map<number, any>();
  for (const ln of modProc.stdout.trim().split("\n").filter(Boolean)) {
    const m = JSON.parse(ln);
    if (typeof m.id === "number") modMap.set(m.id, m);
  }
  if (modMap.get(1)?.result?.resultType !== "complete" || !modMap.get(1)?.result?.supportedVersions?.includes("2026-07-28")) {
    throw new Error(`modern server/discover failed: ${modProc.stdout}`);
  }
  if (!modMap.get(6)?.result?.content?.[0]?.text?.includes("sentinel_owner_404"))
    throw Error("MCP exact id search missed the owner note");
  for (const id of [7, 8]) {
    if (!modMap.get(id)?.result?.content?.[0]?.text?.includes("[emptyQueryTerms:"))
      throw Error("MCP silently dropped empty query warning");
  }
  if (!modMap.get(9)?.result?.content?.[0]?.text?.includes("<find>") ||
      modMap.get(10)?.result?.content?.[0]?.text !== "refused: invalid-argument" ||
      !modMap.get(11)?.result?.structuredContent?.memoryId ||
      modMap.get(12)?.error?.message !== "Invalid params: revision must be a string")
    throw Error("MCP Unicode lengths or argument schema drifted");
  const modTools = (modMap.get(2)?.result?.tools ?? []).map((t: { name: string }) => t.name);
  if (JSON.stringify(modTools) !== JSON.stringify(expectedTools)) {
    throw new Error(`modern tools/list mismatch: ${JSON.stringify(modTools)}`);
  }
  const modNote1 = modMap.get(3)?.result?.structuredContent?.memoryId;
  const modNote2 = modMap.get(4)?.result?.structuredContent?.memoryId;
  if (!modNote1 || modNote1 !== modNote2) {
    throw new Error(`MCP idempotencyKey replay failed: ${JSON.stringify([modMap.get(3), modMap.get(4)])}`);
  }
  if (!modMap.get(5)?.error) {
    throw new Error(`MCP failed to reject unknown argument under modern protocol: ${JSON.stringify(modMap.get(5))}`);
  }

  // 6b. Legacy 2025-11-25 initialize + tool calls + owner/retracted checks
  const legProc = spawnSync(
    bloodBin,
    ["mcp"],
    {
      input:
        [
          JSON.stringify({
            jsonrpc: "2.0",
            id: 1,
            method: "initialize",
            params: { protocolVersion: "2025-11-25", capabilities: {}, clientInfo: { name: "e2e", version: "1.0" } },
          }),
          JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized", params: {} }),
          JSON.stringify({ jsonrpc: "2.0", id: 2, method: "tools/list", params: {} }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 3,
            method: "tools/call",
            params: { name: "note", arguments: { text: "MCP live dispatch test sentinel_mcp_771", idempotencyKey: "mcp-op-1" } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 4,
            method: "tools/call",
            params: { name: "find", arguments: { query: "sentinel_mcp_771" } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 5,
            method: "tools/call",
            params: { name: "note", arguments: { text: "bad\nmultiline" } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 6,
            method: "tools/call",
            params: { name: "retract", arguments: { memoryId: ownerId } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 7,
            method: "tools/call",
            params: { name: "supersede", arguments: { memoryId: ownerId, text: "Agent override attempt" } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 8,
            method: "tools/call",
            params: { name: "retract", arguments: { memoryId: modNote1 } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 9,
            method: "tools/call",
            params: { name: "find", arguments: { query: "sentinel_mod_111" } },
          }),
          JSON.stringify({
            jsonrpc: "2.0",
            id: 10,
            method: "tools/call",
            params: { name: "wake", arguments: {} },
          }),
        ].join("\n") + "\n",
      env: mcpEnv,
      encoding: "utf8",
    },
  );
  if (legProc.status !== 0) throw new Error(`legacy mcp failed: ${legProc.stderr}`);
  const byId = new Map<number, any>();
  for (const ln of legProc.stdout.trim().split("\n").filter(Boolean)) {
    const m = JSON.parse(ln);
    if (typeof m.id === "number") byId.set(m.id, m);
  }
  if (byId.get(1)?.result?.serverInfo?.name !== "relembra" || byId.get(1)?.result?.protocolVersion !== "2025-11-25") {
    throw new Error(`MCP initialize failed: ${legProc.stdout}`);
  }
  if ((byId.get(2)?.result?.tools ?? []).length !== 10) {
    throw new Error(`MCP tools/list expected 10 tools: ${legProc.stdout}`);
  }
  if (!byId.get(3)?.result?.structuredContent?.memoryId || byId.get(3)?.result?.isError) {
    throw new Error(`MCP note failed: ${JSON.stringify(byId.get(3))}`);
  }
  if (!(byId.get(4)?.result?.content?.[0]?.text ?? "").includes("sentinel_mcp_771")) {
    throw new Error(`MCP find missed note: ${JSON.stringify(byId.get(4))}`);
  }
  if (byId.get(5)?.result?.isError !== true || !(byId.get(5)?.result?.content?.[0]?.text ?? "").includes("multi-line")) {
    throw new Error(`MCP guard error check failed: ${JSON.stringify(byId.get(5))}`);
  }
  if (byId.get(6)?.result?.isError !== true || byId.get(7)?.result?.isError !== true) {
    throw new Error(`MCP allowed agent retract/supersede on owner memory: ${JSON.stringify([byId.get(6), byId.get(7)])}`);
  }
  if (byId.get(8)?.result?.isError) {
    throw new Error(`MCP retract agent note failed: ${JSON.stringify(byId.get(8))}`);
  }
  if ((byId.get(9)?.result?.content?.[0]?.text ?? "").includes("sentinel_mod_111")) {
    throw new Error(`MCP find leaked retracted memory: ${JSON.stringify(byId.get(9))}`);
  }
  if ((byId.get(10)?.result?.content?.[0]?.text ?? "").includes("sentinel_mod_111")) {
    throw new Error(`MCP wake leaked retracted memory: ${JSON.stringify(byId.get(10))}`);
  }

  // 7. H-R1 round-trip: TS note + summarize + promote -> Blood redact -> zero canaries -> export -> TS import
  const rtDir = join(dir, "hr1-roundtrip");
  mkdirSync(rtDir, { recursive: true, mode: 0o700 });
  const rtDb = join(rtDir, "relembra.db");
  const promScope = "diff/promoted";
  const rtStore = openSqliteStore({ path: rtDb });
  const rtPrincipal = {
    id: "owner",
    readable: [scope, promScope],
    writable: [scope, promScope],
    promotable: [promScope],
    owned: [scope, promScope],
    trustCeiling: "owner" as const,
  };
  const rtMem = createRelembra({ store: rtStore, policy: () => rtPrincipal });
  const rtProv = { agent: "a", harness: "h", model: "m", host: "local", trust: "owner" as const };
  const rtRoot = await rtMem.note(null, { scope, text: "Root memory canary_root_900", provenance: rtProv });
  await rtMem.submitSummary(null, {
    scope,
    text: "Summary memory canary_sum_901",
    sources: [{ memoryId: rtRoot.id, revision: rtRoot.revision.number }],
    provenance: rtProv,
  });
  await rtMem.promote(null, {
    memoryId: rtRoot.id,
    revision: rtRoot.revision.number,
    scope: promScope,
    provenance: rtProv,
  });
  await rtStore.close();

  // JavaScript sorts carrier IDs by UTF-16 code unit, including in the stored outbox.
  const carrierIds = ["client-\uE000", "client-\u{1F600}"];
  const exposures = new Database(rtDb);
  try {
    for (const id of carrierIds) {
      exposures.run("INSERT INTO exposures (carrier_id,memory_id,carrier_kind,first_seen) VALUES (?,?,'agent',1)", [id, rtRoot.id]);
    }
  } finally {
    exposures.close();
  }

  const ptyHelper = join(dir, "pty_confirm.py");
  writeFileSync(
    ptyHelper,
    `import fcntl, os, pty, re, select, subprocess, sys, termios, time
cmd = sys.argv[1:]
master, slave = pty.openpty()
def setup_ctty():
    os.setsid()
    fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
proc = subprocess.Popen(cmd, stdin=slave, stdout=slave, stderr=slave, preexec_fn=setup_ctty, close_fds=True)
os.close(slave)
buf = b""
sent = False
deadline = time.time() + 10
while time.time() < deadline:
    r, _, _ = select.select([master], [], [], 0.1)
    if r:
        try:
            chunk = os.read(master, 4096)
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
        if not sent:
            m = re.search(r"Type\\s+([A-Za-z0-9]{6})\\s+to confirm", buf.decode("utf-8", "replace"))
            if m:
                os.write(master, (m.group(1) + "\\n").encode())
                sent = True
    elif proc.poll() is not None:
        break
rc = proc.wait(timeout=5)
os.close(master)
sys.stdout.buffer.write(buf)
sys.exit(rc)
`,
  );
  const redProc = spawnSync("python3", [ptyHelper, bloodBin, "redact", rtRoot.id, "--json"], {
    env: { ...process.env, RELEMBRA_HOME: rtDir, RELEMBRA_SCOPE: scope },
    encoding: "utf8",
  });
  if (redProc.status !== 0) throw new Error(`blood redact failed: ${redProc.stdout} ${redProc.stderr}`);
  const outbox = new Database(rtDb, { readonly: true });
  try {
    const row = outbox.query("SELECT carriers FROM erasure_outbox WHERE memory_id = ?").get(rtRoot.id) as { carriers: string };
    assert.deepEqual(JSON.parse(row.carriers).map((c: { id: string }) => c.id), carrierIds.toSorted());
  } finally {
    outbox.close();
  }
  for (const suffix of ["", "-wal", "-shm"]) {
    const f = `${rtDb}${suffix}`;
    if (!existsSync(f)) continue;
    const raw = readFileSync(f, "latin1");
    for (const canary of ["canary_root_900", "canary_sum_901"]) {
      if (raw.includes(canary)) throw new Error(`H-R1 canary ${canary} leaked in ${f}`);
    }
  }
  const expScope1 = spawnSync(bloodBin, ["export"], {
    env: { ...process.env, RELEMBRA_HOME: rtDir, RELEMBRA_SCOPE: scope },
    encoding: "utf8",
  });
  const expScope2 = spawnSync(bloodBin, ["export"], {
    env: { ...process.env, RELEMBRA_HOME: rtDir, RELEMBRA_SCOPE: promScope },
    encoding: "utf8",
  });
  if (expScope1.status !== 0 || expScope2.status !== 0) {
    throw new Error(`H-R1 blood export failed: ${expScope1.stderr} ${expScope2.stderr}`);
  }
  const sumEvtLine = expScope1.stdout.trim().split("\n").slice(1).map((l) => JSON.parse(l)).find((e) => e.kind === "summarize");
  if (!sumEvtLine || sumEvtLine.redacted !== true || !Array.isArray(sumEvtLine.sources) || "revision" in sumEvtLine) {
    throw new Error(`H-R1 invalid redacted summarize event: ${JSON.stringify(sumEvtLine)}`);
  }
  const promLines = expScope2.stdout.trim().split("\n");
  const promHdr = JSON.parse(promLines[0] as string);
  const promEvtLine = promLines.slice(1).map((l) => JSON.parse(l)).find((e) => e.kind === "promote");
  if (promHdr.format !== 2 || !promEvtLine || promEvtLine.redacted !== true || typeof promEvtLine.origin?.memoryId !== "string" || "revision" in promEvtLine) {
    throw new Error(`H-R1 invalid redacted promote export: ${expScope2.stdout}`);
  }
  for (const [label, sc, payload] of [["s1", scope, expScope1.stdout], ["s2", promScope, expScope2.stdout]] as const) {
    const tDir = join(dir, `hr1-imp-${label}`);
    mkdirSync(tDir, { recursive: true, mode: 0o700 });
    const fPath = join(dir, `hr1-${label}.jsonl`);
    writeFileSync(fPath, payload, "utf8");
    const tEnv = { ...process.env, RELEMBRA_HOME: tDir, RELEMBRA_SCOPE: sc, RELEMBRA_GLOBAL_SCOPE: "" };
    if (spawnSync(tsBin, ["init"], { env: tEnv }).status !== 0) throw new Error(`ts init ${label} failed`);
    const imp = spawnSync(tsBin, ["import", fPath, "--json"], { env: tEnv, encoding: "utf8" });
    if (imp.status !== 0) throw new Error(`H-R1 TS import ${label} failed: ${imp.stdout} ${imp.stderr}`);
  }

  console.log(
    JSON.stringify({
      ok: true,
      guardChecks,
      queryChecks,
      wakeByteIdentical: true,
      exportLinesMatched: tsExp.length,
      tsImportOfBloodExport: true,
      mcpDualEra10ToolsE2e: true,
      mcpSecurityE2e: true,
      redactedSummaryPromoteRoundTrip: true,
    }),
  );
} finally {
  rmSync(dir, { recursive: true, force: true });
}
