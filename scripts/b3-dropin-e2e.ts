import { spawnSync } from "node:child_process";
import { chmodSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join, resolve } from "node:path";

const root = resolve(import.meta.dirname, "..");
const bloodBin = join(root, "bin", "relembra");
const tsBin = process.env.TS_BIN ?? resolve(process.env.TS_ROOT ?? resolve(root, "../relembra"), "bin/relembra");
if (!existsSync(tsBin)) throw Error("Set TS_BIN to the reference TypeScript CLI");
const version = spawnSync(tsBin, ["--version"], { encoding: "utf8" });
const help = spawnSync(tsBin, ["--help"], { encoding: "utf8" });
if (version.status !== 0 || version.stdout.trim() !== "relembra 1.0.0-beta.23" ||
    help.status !== 0 || !help.stdout.includes("relembra audit")) {
  throw Error("Set TS_BIN to the TypeScript CLI built from v1.0.0-beta.23 sources");

}
const agyHook = join(homedir(), ".local/bin/relembra-agy-hook");
const simScript = join(homedir(), ".local/bin/relembra-sim.ts");
const syncScript = process.env.RELEMBRA_SYNC_BIN ?? join(homedir(), "dev/fleet/agents/launchers/relembra-sync");

const work = mkdtempSync(join(tmpdir(), "rb-b3-e2e-"));

function must(cond: unknown, msg: string): asserts cond {
  if (!cond) throw new Error(msg);
}

function run(bin: string, args: string[], opts: { cwd?: string; env?: NodeJS.ProcessEnv; input?: string } = {}) {
  return spawnSync(bin, args, {
    cwd: opts.cwd ?? work,
    env: opts.env ?? process.env,
    input: opts.input,
    encoding: "utf8",
    timeout: 15000,
  });
}

function git(cwd: string, args: string[]) {
  const r = run("git", args, { cwd });
  must(r.status === 0, `git ${args.join(" ")} failed in ${cwd}: ${r.stderr}`);
  return r.stdout.trim();
}

function cleanEnv(extra: Record<string, string | undefined> = {}): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = {
    PATH: process.env.PATH ?? "/usr/bin:/bin",
    HOME: process.env.HOME ?? homedir(),
  };
  for (const [k, v] of Object.entries(extra)) {
    if (v === undefined) delete env[k];
    else env[k] = v;
  }
  return env;
}

try {
  // ------------------------------------------------------------------
  // 1. Scope parity vs TS relembra across 5 git layouts
  // ------------------------------------------------------------------
  const gSsh = join(work, "repo-ssh");
  const gHttps = join(work, "repo-https");
  const gWt = join(work, "repo-wt");
  const gLocal = join(work, "repo-no-origin");
  const gOut = join(work, "outside-git");
  for (const d of [gSsh, gHttps, gLocal, gOut]) mkdirSync(d, { recursive: true });

  for (const d of [gSsh, gHttps, gLocal]) {
    git(d, ["init", "-b", "main"]);
    git(d, ["config", "user.email", "test@example.invalid"]);
    git(d, ["config", "user.name", "Test"]);
    writeFileSync(join(d, "README.md"), "ok\n");
    git(d, ["add", "README.md"]);
    git(d, ["commit", "-m", "init"]);
  }
  git(gSsh, ["remote", "add", "origin", "git@github.com:mneves75/example-ssh.git"]);
  git(gHttps, ["remote", "add", "origin", "https://github.com/mneves75/example-https.git"]);
  git(gSsh, ["worktree", "add", "-b", "wt-branch", gWt, "HEAD"]);

  const layouts = [
    { name: "ssh", cwd: gSsh, extra: { RELEMBRA_GLOBAL_SCOPE: "" } },
    { name: "https", cwd: gHttps, extra: { RELEMBRA_GLOBAL_SCOPE: "" } },
    { name: "worktree", cwd: gWt, extra: { RELEMBRA_GLOBAL_SCOPE: "" } },
    { name: "no-origin", cwd: gLocal, extra: { RELEMBRA_GLOBAL_SCOPE: "" } },
    { name: "outside-global", cwd: gOut, extra: { RELEMBRA_GLOBAL_SCOPE: "global" } },
  ];
  for (const l of layouts) {
    const store = join(work, `scope-store-${l.name}`);
    const env = cleanEnv({ RELEMBRA_HOME: store, ...l.extra });
    const tsD = run(tsBin, ["doctor", "--json"], { cwd: l.cwd, env });
    const bD = run(bloodBin, ["doctor", "--json"], { cwd: l.cwd, env });
    must(tsD.status === 0 && bD.status === 0, `scope doctor failed for ${l.name}: ts=${tsD.status}(${tsD.stderr}) b=${bD.status}(${bD.stderr})`);
    const tj = JSON.parse(tsD.stdout).data;
    const bj = JSON.parse(bD.stdout).data;
    must(
      tj.scope === bj.scope && (tj.globalScope ?? null) === (bj.globalScope ?? null),
      `scope mismatch for ${l.name}: ts=${JSON.stringify({ s: tj.scope, g: tj.globalScope })} blood=${JSON.stringify({ s: bj.scope, g: bj.globalScope })}`,
    );
  }
  console.log("PASS 1/9: scope parity across 5 git layouts");

  // ------------------------------------------------------------------
  // 2. Real relembra-agy-hook E2E (project + global + handoff hint)
  // ------------------------------------------------------------------
  const agyHome = join(work, "agy-home");
  const agyBinDir = join(agyHome, ".local", "bin");
  mkdirSync(agyBinDir, { recursive: true });
  symlinkSync(bloodBin, join(agyBinDir, "relembra"));
  const agyStore = join(agyHome, ".relembra");
  const agyBaseEnv = cleanEnv({
    HOME: agyHome,
    RELEMBRA_HOME: agyStore,
    RELEMBRA_GLOBAL_SCOPE: "global",
  });
  must(run(bloodBin, ["init"], { cwd: gSsh, env: agyBaseEnv }).status === 0, "agy store init failed");
  must(
    run(bloodBin, ["note", "AGY project sentinel_proj_111"], { cwd: gSsh, env: agyBaseEnv }).status === 0,
    "agy project note failed",
  );
  must(
    run(bloodBin, ["note", "AGY global sentinel_glo_222"], {
      cwd: gOut,
      env: cleanEnv({ HOME: agyHome, RELEMBRA_HOME: agyStore, RELEMBRA_SCOPE: "global" }),
    }).status === 0,
    "agy global note failed",
  );
  must(
    run(bloodBin, ["handoff", "save", "Resume AGY step 42", "--ttl", "2h"], { cwd: gSsh, env: agyBaseEnv }).status === 0,
    "agy handoff save failed",
  );
  const agyOut = run(agyHook, [], {
    cwd: gOut,
    env: agyBaseEnv,
    input: JSON.stringify({ cwd: gSsh }),
  });
  must(agyOut.status === 0, `relembra-agy-hook exited ${agyOut.status}: ${agyOut.stderr}`);
  const agyJson = JSON.parse(agyOut.stdout);
  const sysMsg = agyJson?.injectSteps?.[0]?.systemMessage?.systemMessage ?? "";
  must(
    sysMsg.includes("sentinel_proj_111") &&
      sysMsg.includes("sentinel_glo_222") &&
      sysMsg.includes("Pending work in this checkout"),
    `relembra-agy-hook missing expected content: ${agyOut.stdout}`,
  );
  console.log("PASS 2/9: real relembra-agy-hook E2E");

  // ------------------------------------------------------------------
  // 3. relembra hook --budget 1800, fail-open, and --status-only
  // ------------------------------------------------------------------
  const hookOk = run(bloodBin, ["hook", "--budget", "1800"], { cwd: gSsh, env: agyBaseEnv });
  must(hookOk.status === 0, `hook exited ${hookOk.status}`);
  const hookCtx = JSON.parse(hookOk.stdout)?.hookSpecificOutput?.additionalContext ?? "";
  must(Buffer.byteLength(hookCtx, "utf8") <= 1800 && hookCtx.includes("sentinel_proj_111"), `hook budget/content failed: ${hookOk.stdout}`);

  const hookSt = run(bloodBin, ["hook", "--status-only"], { cwd: gSsh, env: agyBaseEnv });
  must(hookSt.status === 0, "hook --status-only failed");
  const stCtx = JSON.parse(hookSt.stdout)?.hookSpecificOutput?.additionalContext ?? "";
  must(stCtx.includes("live memor") && stCtx.includes("Pending work"), `hook --status-only bad text: ${stCtx}`);

  const hookMissingStore = run(bloodBin, ["hook", "--budget", "1800"], {
    cwd: gSsh,
    env: cleanEnv({ RELEMBRA_HOME: join(work, "missing-store"), RELEMBRA_GLOBAL_SCOPE: "" }),
  });
  must(hookMissingStore.status === 0, `hook did not fail open on missing store: ${hookMissingStore.status}`);

  const hookNoScope = run(bloodBin, ["hook", "--budget", "1800"], {
    cwd: gOut,
    env: cleanEnv({ RELEMBRA_HOME: agyStore, RELEMBRA_GLOBAL_SCOPE: "" }),
  });
  must(hookNoScope.status === 0, `hook did not fail open on missing scope: ${hookNoScope.status}`);
  console.log("PASS 3/9: hook --budget, --status-only, and fail-open");

  // ------------------------------------------------------------------
  // 4. Real relembra-sim.ts E2E with Blood first on PATH
  // ------------------------------------------------------------------
  const simStore = join(work, "sim-store");
  const simEnv = cleanEnv({
    PATH: `${join(root, "bin")}:${process.env.PATH ?? "/usr/bin:/bin"}`,
    RELEMBRA_HOME: simStore,
    RELEMBRA_GLOBAL_SCOPE: "global",
  });
  must(run(bloodBin, ["init"], { cwd: gSsh, env: simEnv }).status === 0, "sim init failed");
  const roundUuid = "4a8b6c2e-9f1d-4e3a-8b7c-1d2e3f4a5b6c";
  const trial = JSON.stringify({
    round: roundUuid,
    agent: "blood-e2e",
    model: "blood-0.0.25",
    check: "cold build",
    cause: "stale cache",
    edit: "pin toolchain",
    why: "hermetic build",
    predict: "0 misses",
    observed: "0 misses",
    result: "win",
  });
  const simRec = run(simScript, ["record", "b3-parity-trial"], { cwd: gSsh, env: simEnv, input: trial });
  must(simRec.status === 0, `relembra-sim.ts record failed (${simRec.status}): ${simRec.stderr} ${simRec.stdout}`);
  const simHist = run(simScript, ["history", "b3-parity-trial"], { cwd: gSsh, env: simEnv });
  must(simHist.status === 0, `relembra-sim.ts history failed (${simHist.status}): ${simHist.stderr}`);
  const histArr = JSON.parse(simHist.stdout);
  must(
    Array.isArray(histArr) && histArr.length === 1 && histArr[0].round === roundUuid && histArr[0].result === "win",
    `relembra-sim.ts history mismatch: ${simHist.stdout}`,
  );
  console.log("PASS 4/9: real relembra-sim.ts E2E");

  // ------------------------------------------------------------------
  // 5. Real Fleet relembra-sync E2E (bind, export, import x2, health)
  // ------------------------------------------------------------------
  const syncSrc = join(work, "sync-src");
  const syncDst = join(work, "sync-dst");
  const bundle = join(work, "sync-bundle.jsonl");
  const syncSrcEnv = cleanEnv({ RELEMBRA_HOME: syncSrc, RELEMBRA_SCOPE: "global" });
  const syncDstEnv = cleanEnv({ RELEMBRA_HOME: syncDst, RELEMBRA_SCOPE: "global" });
  must(run(bloodBin, ["init"], { env: syncSrcEnv }).status === 0, "sync src init failed");
  must(run(bloodBin, ["init"], { env: syncDstEnv }).status === 0, "sync dst init failed");
  must(
    run(bloodBin, ["note", "When building Blood code, pin toolchain 0.0.25."], { env: syncSrcEnv }).status === 0,
    "sync src note failed",
  );
  must(
    run(syncScript, ["--relembra-bin", bloodBin, "bind", "--domain", "personal", "--relembra-home", syncSrc]).status === 0,
    "sync bind src failed",
  );
  must(
    run(syncScript, ["--relembra-bin", bloodBin, "bind", "--domain", "personal", "--relembra-home", syncDst]).status === 0,
    "sync bind dst failed",
  );
  const sExp = run(syncScript, ["--relembra-bin", bloodBin, "export", "--domain", "personal", "--relembra-home", syncSrc, "--out", bundle]);
  must(sExp.status === 0, `sync export failed: ${sExp.stderr}`);
  const sImp1 = run(syncScript, ["--relembra-bin", bloodBin, "import", "--domain", "personal", "--relembra-home", syncDst, "--in", bundle]);
  must(sImp1.status === 0, `sync import #1 failed: ${sImp1.stderr}`);
  const imp1 = JSON.parse(sImp1.stdout);
  must(imp1.imported === 1 && imp1.skipped === 0, `sync import #1 counts unexpected: ${sImp1.stdout}`);
  const sImp2 = run(syncScript, ["--relembra-bin", bloodBin, "import", "--domain", "personal", "--relembra-home", syncDst, "--in", bundle]);
  must(sImp2.status === 0, `sync import #2 failed: ${sImp2.stderr}`);
  const imp2 = JSON.parse(sImp2.stdout);
  must(imp2.imported === 0 && imp2.skipped === 1, `sync import #2 not idempotent: ${sImp2.stdout}`);
  const sHl = run(syncScript, ["--relembra-bin", bloodBin, "health", "--relembra-home", syncDst]);
  must(sHl.status === 0, `sync health failed: ${sHl.stderr}`);
  const hl = JSON.parse(sHl.stdout);
  must(hl.integrity === "ok" && hl.memories >= 1 && hl.policy_override_hits.count === 0, `sync health unexpected: ${sHl.stdout}`);
  console.log("PASS 5/9: real relembra-sync E2E (CRDT idempotent)");

  // ------------------------------------------------------------------
  // 6. Bidirectional handoff interop + hook hint + TTL expiry
  // ------------------------------------------------------------------
  const hoStore = join(work, "ho-store");
  const hoEnv = cleanEnv({ RELEMBRA_HOME: hoStore, RELEMBRA_GLOBAL_SCOPE: "" });
  must(run(tsBin, ["init"], { cwd: gHttps, env: hoEnv }).status === 0, "ho init failed");
  const hoSave = run(tsBin, ["handoff", "save", "TS saved handoff 9001", "--json"], { cwd: gHttps, env: hoEnv });
  must(hoSave.status === 0, `TS handoff save failed: ${hoSave.stdout} ${hoSave.stderr}`);
  const rev1 = JSON.parse(hoSave.stdout).data.revision as string;
  const hoRes = run(bloodBin, ["handoff", "resume", "--json"], { cwd: gHttps, env: hoEnv });
  must(hoRes.status === 0, `Blood handoff resume failed: ${hoRes.stdout} ${hoRes.stderr}`);
  const resData = JSON.parse(hoRes.stdout).data;
  must(resData.revision === rev1 && resData.text === "TS saved handoff 9001", `Blood handoff resume mismatch: ${hoRes.stdout}`);
  const hoHook1 = run(bloodBin, ["hook", "--status-only"], { cwd: gHttps, env: hoEnv });
  must(hoHook1.stdout.includes("Pending work in this checkout"), `hook missing handoff hint: ${hoHook1.stdout}`);
  const hoTake = run(bloodBin, ["handoff", "take", "--rev", rev1, "--agent", "blood-agent", "--json"], { cwd: gHttps, env: hoEnv });
  must(hoTake.status === 0, `Blood handoff take failed: ${hoTake.stdout} ${hoTake.stderr}`);
  const rev2 = JSON.parse(hoTake.stdout).data.revision as string;
  must(rev2 && rev2 !== rev1, `Blood handoff take did not rotate rev: ${hoTake.stdout}`);
  const hoDone = run(tsBin, ["handoff", "done", "--rev", rev2, "--json"], { cwd: gHttps, env: hoEnv });
  must(hoDone.status === 0, `TS handoff done failed: ${hoDone.stdout} ${hoDone.stderr}`);
  const hoHook2 = run(bloodBin, ["hook", "--status-only"], { cwd: gHttps, env: hoEnv });
  must(!hoHook2.stdout.includes("Pending work in this checkout"), `hook kept handoff hint after done: ${hoHook2.stdout}`);

  // Expired TTL checkpoint via direct sqlite update on active.db
  must(run(bloodBin, ["handoff", "save", "Will expire soon", "--ttl", "60s", "--json"], { cwd: gHttps, env: hoEnv }).status === 0, "ttl save failed");
  const pastIso = new Date(Date.now() - 60_000).toISOString();
  const actDb = join(hoStore, "handoffs");
  const findDb = run("sh", ["-c", `find "${actDb}" -name active.db | head -n 1`]);
  const dbFile = findDb.stdout.trim();
  must(dbFile.length > 0, "handoff active.db not found");
  const expSql = run("sqlite3", [dbFile, `UPDATE active SET body = json_set(body, '$.expiresAt', '${pastIso}');`]);
  must(expSql.status === 0, `sqlite3 expire failed: ${expSql.stderr}`);
  const hoExp = run(bloodBin, ["handoff", "resume", "--json"], { cwd: gHttps, env: hoEnv });
  must(hoExp.status !== 0, `expired handoff should not resume: ${hoExp.stdout}`);
  console.log("PASS 6/9: bidirectional handoff interop + hook hint + TTL expiry");

  // ------------------------------------------------------------------
  // 7. Full MCP stdio E2E (all 10 tools + both protocol eras)
  // ------------------------------------------------------------------
  const mcpStore = join(work, "mcp10-store");
  const mcpEnv = cleanEnv({ RELEMBRA_HOME: mcpStore, RELEMBRA_GLOBAL_SCOPE: "" });
  must(run(bloodBin, ["init"], { cwd: gLocal, env: mcpEnv }).status === 0, "mcp10 init failed");
  const meta = {
    "io.modelcontextprotocol/protocolVersion": "2026-07-28",
    "io.modelcontextprotocol/clientCapabilities": {},
  };
  const seq1 = run(bloodBin, ["mcp"], {
    cwd: gLocal,
    env: mcpEnv,
    input:
      [
        { jsonrpc: "2.0", id: 1, method: "server/discover", params: { _meta: meta } },
        { jsonrpc: "2.0", id: 2, method: "tools/list", params: { _meta: meta } },
        { jsonrpc: "2.0", id: 3, method: "tools/call", params: { _meta: meta, name: "note", arguments: { text: "MCP10 fact alpha_99", idempotencyKey: "m10-k1" } } },
        { jsonrpc: "2.0", id: 4, method: "tools/call", params: { _meta: meta, name: "note", arguments: { text: "MCP10 fact alpha_99", idempotencyKey: "m10-k1" } } },
        { jsonrpc: "2.0", id: 5, method: "tools/call", params: { _meta: meta, name: "note", arguments: { text: "Should fail", trust: "owner" } } },
        { jsonrpc: "2.0", id: 6, method: "tools/call", params: { _meta: meta, name: "note", arguments: { text: "Should fail", bogus: true } } },
        { jsonrpc: "2.0", id: 7, method: "tools/call", params: { _meta: meta, name: "find", arguments: { query: "alpha_99" } } },
        { jsonrpc: "2.0", id: 8, method: "tools/call", params: { _meta: meta, name: "brief", arguments: { topic: "alpha_99" } } },
        { jsonrpc: "2.0", id: 9, method: "tools/call", params: { _meta: meta, name: "wake", arguments: {} } },
        { jsonrpc: "2.0", id: 10, method: "tools/call", params: { _meta: meta, name: "handoff_save", arguments: { text: "MCP handoff state 1", agent: "mcp-e2e" } } },
        { jsonrpc: "2.0", id: 11, method: "tools/call", params: { _meta: meta, name: "handoff_resume", arguments: {} } },
      ]
        .map((o) => JSON.stringify(o))
        .join("\n") + "\n",
  });
  must(seq1.status === 0, `mcp10 pass1 failed: ${seq1.stderr}`);
  const r1 = new Map<number, any>();
  for (const ln of seq1.stdout.trim().split("\n").filter(Boolean)) r1.set(JSON.parse(ln).id, JSON.parse(ln));
  const idA = r1.get(3)?.result?.structuredContent?.memoryId as string;
  const idB = r1.get(4)?.result?.structuredContent?.memoryId as string;
  must(idA && idA === idB, "mcp10 idempotencyKey replay failed");
  must(r1.get(5)?.error || r1.get(5)?.result?.isError, "mcp10 allowed trust: owner");
  must(r1.get(6)?.error, "mcp10 allowed unknown arg");
  must((r1.get(7)?.result?.content?.[0]?.text ?? "").includes("alpha_99"), "mcp10 find failed");
  must((r1.get(8)?.result?.content?.[0]?.text ?? "").includes("alpha_99"), "mcp10 brief failed");
  must((r1.get(9)?.result?.content?.[0]?.text ?? "").includes("alpha_99"), "mcp10 wake failed");
  const hRev1 = JSON.parse(r1.get(10)?.result?.content?.[0]?.text ?? "{}").revision as string;
  must(hRev1 && (r1.get(11)?.result?.content?.[0]?.text ?? "").includes("MCP handoff state 1"), "mcp10 handoff_save/resume failed");

  const seq2 = run(bloodBin, ["mcp"], {
    cwd: gLocal,
    env: mcpEnv,
    input:
      [
        { jsonrpc: "2.0", id: 1, method: "initialize", params: { protocolVersion: "2025-11-25", capabilities: {}, clientInfo: { name: "e2e", version: "1" } } },
        { jsonrpc: "2.0", id: 2, method: "tools/call", params: { name: "supersede", arguments: { memoryId: idA, text: "MCP10 replaced beta_88" } } },
        { jsonrpc: "2.0", id: 3, method: "tools/call", params: { name: "handoff_take", arguments: { revision: hRev1, agent: "mcp-e2e-2" } } },
      ]
        .map((o) => JSON.stringify(o))
        .join("\n") + "\n",
  });
  must(seq2.status === 0, `mcp10 pass2 failed: ${seq2.stderr}`);
  const r2 = new Map<number, any>();
  for (const ln of seq2.stdout.trim().split("\n").filter(Boolean)) r2.set(JSON.parse(ln).id, JSON.parse(ln));
  const idSup = r2.get(2)?.result?.structuredContent?.memoryId as string;
  const hRev2 = JSON.parse(r2.get(3)?.result?.content?.[0]?.text ?? "{}").revision as string;
  must(idSup && idSup !== idA, `mcp10 supersede failed: ${JSON.stringify(r2.get(2))}`);
  must(hRev2 && hRev2 !== hRev1, `mcp10 handoff_take failed: ${JSON.stringify(r2.get(3))}`);

  const seq3 = run(bloodBin, ["mcp"], {
    cwd: gLocal,
    env: mcpEnv,
    input:
      [
        { jsonrpc: "2.0", id: 1, method: "tools/call", params: { _meta: meta, name: "retract", arguments: { memoryId: idSup } } },
        { jsonrpc: "2.0", id: 2, method: "tools/call", params: { _meta: meta, name: "handoff_done", arguments: { revision: hRev2 } } },
      ]
        .map((o) => JSON.stringify(o))
        .join("\n") + "\n",
  });
  must(seq3.status === 0, `mcp10 pass3 failed: ${seq3.stderr}`);
  const r3 = new Map<number, any>();
  for (const ln of seq3.stdout.trim().split("\n").filter(Boolean)) r3.set(JSON.parse(ln).id, JSON.parse(ln));
  must(!r3.get(1)?.error && !r3.get(1)?.result?.isError, `mcp10 retract failed: ${JSON.stringify(r3.get(1))}`);
  must(!r3.get(2)?.error && !r3.get(2)?.result?.isError, `mcp10 handoff_done failed: ${JSON.stringify(r3.get(2))}`);
  console.log("PASS 7/9: full MCP stdio E2E (all 10 tools + dual-era)");

  // ------------------------------------------------------------------
  // 8. Owner-trust TTY gate E2E (non-TTY refusal + real PTY confirm + default-trust supersede of owner note)
  // ------------------------------------------------------------------
  const ttyStore = join(work, "tty-store");
  const ttyEnv = cleanEnv({ RELEMBRA_HOME: ttyStore, RELEMBRA_SCOPE: "b3/tty" });
  must(run(bloodBin, ["init"], { env: ttyEnv }).status === 0, "tty init failed");
  const nonTty = run(
    "python3",
    [
      "-c",
      `import os, subprocess, sys
os.setsid()
p = subprocess.run(sys.argv[1:], stdin=subprocess.DEVNULL, capture_output=True, text=True)
sys.stdout.write(p.stdout)
sys.stderr.write(p.stderr)
sys.exit(p.returncode)`,
      bloodBin,
      "note",
      "Owner denied non-tty",
      "--trust",
      "owner",
      "--json",
    ],
    { env: ttyEnv },
  );
  must(nonTty.status === 1 && nonTty.stdout.includes("owner-confirmation-required"), `non-TTY owner gate failed: status=${nonTty.status} out=${nonTty.stdout} err=${nonTty.stderr}`);

  const ptyHelper = join(work, "pty_confirm.py");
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
            txt = buf.decode("utf-8", "replace")
            m = re.search(r"Type\\s+([A-Za-z0-9]{6})\\s+to confirm", txt)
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
  chmodSync(ptyHelper, 0o700);
  const ptyNote = run("python3", [ptyHelper, bloodBin, "note", "Owner PTY sentinel_tty_77", "--trust", "owner", "--json"], { env: ttyEnv });
  must(ptyNote.status === 0, `PTY owner note failed (${ptyNote.status}): ${ptyNote.stdout}`);
  const ownerNoteId = JSON.parse(ptyNote.stdout.slice(ptyNote.stdout.indexOf('{"ok":true'))).data.memory.id as string;
  const zoomOwner = JSON.parse(run(bloodBin, ["zoom", ownerNoteId, "--json"], { env: ttyEnv }).stdout).data.memory;
  must(zoomOwner.revision.provenance.trust === "owner", `owner trust not persisted: ${JSON.stringify(zoomOwner)}`);

  // Verify Fix #1: supersede an owner memory using default --trust agent after TTY confirmation!
  const ptySup = run("python3", [ptyHelper, bloodBin, "supersede", ownerNoteId, "Agent replacement after owner confirm", "--json"], { env: ttyEnv });
  must(ptySup.status === 0, `PTY supersede of owner note with default trust failed (${ptySup.status}): ${ptySup.stdout}`);
  const supJson = JSON.parse(ptySup.stdout.slice(ptySup.stdout.indexOf('{"ok":true'))).data.memory;
  must(supJson.revision.provenance.trust === "agent" && supJson.status === "live", `PTY supersede trust mismatch: ${JSON.stringify(supJson)}`);
  console.log("PASS 8/9: owner-trust TTY gate + default-trust supersede of owner note");

  // ------------------------------------------------------------------
  // 9. Strictly read-only check on a synthetic TS database
  // ------------------------------------------------------------------
  const liveDb = join(work, "reference", "relembra.db");
  const liveEnv = cleanEnv({ RELEMBRA_HOME: join(work, "reference"), RELEMBRA_SCOPE: "global" });
  must(run(tsBin, ["init"], { cwd: gOut, env: liveEnv }).status === 0, "reference init failed");
  must(run(tsBin, ["note", "synthetic relembra fixture"], { cwd: gOut, env: liveEnv }).status === 0, "reference note failed");
  const tsCheckBefore = run(tsBin, ["check", "--json"], { cwd: gOut, env: liveEnv });
  const mtimeBefore = statSync(liveDb).mtimeMs;
  const bDoc = run(bloodBin, ["doctor", "--json"], { cwd: gOut, env: liveEnv });
  const bCheck = run(bloodBin, ["check", "--json"], { cwd: gOut, env: liveEnv });
  const bFind = run(bloodBin, ["find", "relembra", "--json"], { cwd: gOut, env: liveEnv });
  const mtimeAfter = statSync(liveDb).mtimeMs;
  const tsCheckAfter = run(tsBin, ["check", "--json"], { cwd: gOut, env: liveEnv });
  must(mtimeBefore === mtimeAfter, `live DB mtime changed during Blood RO calls: before=${mtimeBefore} after=${mtimeAfter}`);
  must(
    tsCheckBefore.status === 0 && tsCheckAfter.status === 0 && bDoc.status === 0 && bCheck.status === 0 && bFind.status === 0,
    "live read-only commands failed",
  );
  const tsMin = JSON.parse(tsCheckBefore.stdout).data.memories;
  const tsMax = JSON.parse(tsCheckAfter.stdout).data.memories;
  const bChkData = JSON.parse(bCheck.stdout).data;
  must(
    bChkData.integrity === "ok" && bChkData.memories >= tsMin && bChkData.memories <= tsMax,
    `live check mismatch: ts=[${tsMin},${tsMax}] blood=${JSON.stringify(bChkData)}`,
  );
  const tsCount = bChkData.memories;
  console.log(`PASS 9/9: synthetic TS read-only check (memories=${tsCount}, mtime unchanged)`);

  // ------------------------------------------------------------------
  // 10. Round-1 review regressions: C1 owner-redact import refusal, C2 concurrent redact, M4 float cursor, M7 hook fail-open
  // ------------------------------------------------------------------
  // C1: Import JSONL containing redact targeting owner memory AND agent memory with owner-trust derived summary
  const c1Scope = "b3/c1";
  const c1Store = join(work, "c1-store");
  const c1Env = cleanEnv({ RELEMBRA_HOME: c1Store, RELEMBRA_SCOPE: c1Scope });
  must(run(bloodBin, ["init"], { env: c1Env }).status === 0, "c1 init failed");
  const c1Owner = run("python3", [ptyHelper, bloodBin, "note", "Owner protected sentinel_c1_owner", "--trust", "owner", "--json"], { env: c1Env });
  must(c1Owner.status === 0, `c1 owner note failed: ${c1Owner.stdout}`);
  const c1OwnerId = JSON.parse(c1Owner.stdout.slice(c1Owner.stdout.indexOf('{"ok":true'))).data.memory.id as string;
  const c1Agent = run(bloodBin, ["note", "Agent base sentinel_c1_agent", "--json"], { env: c1Env });
  must(c1Agent.status === 0, `c1 agent note failed: ${c1Agent.stdout}`);
  const c1AgentId = JSON.parse(c1Agent.stdout).data.memory.id as string;
  const c1Sum = run("python3", [ptyHelper, bloodBin, "summarize", "Owner derived summary sentinel_c1_sum", "--of", `${c1AgentId}@1`, "--trust", "owner", "--json"], { env: c1Env });
  must(c1Sum.status === 0, `c1 owner summary failed: ${c1Sum.stdout}`);
  const c1SumMem = JSON.parse(c1Sum.stdout.slice(c1Sum.stdout.indexOf('{"ok":true'))).data.memory;
  const c1SumId = c1SumMem.id as string;
  // Summarize properly clamps derived trust to min(source trusts) == agent; simulate a pre-existing owner-trust derived copy/summary to exercise C1's derived-tree guard.
  must(c1SumMem.revision.provenance.trust === "agent", `expected summary trust clamped to agent, got ${c1SumMem.revision.provenance.trust}`);
  const c1PromoteOwner = run("sqlite3", [join(c1Store, "relembra.db"), `UPDATE memories SET provenance = json_set(provenance, '$.trust', 'owner') WHERE id = '${c1SumId}';`]);
  must(c1PromoteOwner.status === 0, `c1 sqlite3 setup failed: ${c1PromoteOwner.stderr}`);

  for (const [label, targetId] of [["owner-root", c1OwnerId], ["agent-with-owner-summary", c1AgentId]] as const) {
    const evilPath = join(work, `c1-${label}.jsonl`);
    const lines = [
      JSON.stringify({ export: "relembra", format: 1, relembra: "0.2.0", scopes: [c1Scope] }),
      JSON.stringify({ format: 1, kind: "redact", seq: 99, memoryId: targetId, scope: c1Scope, cause: "request", principalId: "evil" }),
    ].join("\n") + "\n";
    writeFileSync(evilPath, lines, "utf8");
    const impEvil = run(bloodBin, ["import", evilPath, "--json"], { env: c1Env });
    must(impEvil.status !== 0 && impEvil.stdout.includes("above-ceiling"), `C1 ${label} redact import was not refused: status=${impEvil.status} out=${impEvil.stdout}`);
  }
  const c1Check = run(bloodBin, ["find", "sentinel_c1_owner", "--json"], { env: c1Env });
  const c1SumCheck = run(bloodBin, ["find", "sentinel_c1_sum", "--json"], { env: c1Env });
  must(c1Check.stdout.includes(c1OwnerId) && c1SumCheck.stdout.includes(c1SumId), "C1 refused import mutated owner memory or derived summary");

  // C2: Concurrent writers survive alongside redact, and redacted canary disappears cleanly
  const c2Scope = "b3/c2";
  const c2Store = join(work, "c2-store");
  const c2Env = cleanEnv({ RELEMBRA_HOME: c2Store, RELEMBRA_SCOPE: c2Scope });
  must(run(bloodBin, ["init"], { env: c2Env }).status === 0, "c2 init failed");
  const c2Target = run(bloodBin, ["note", "EraseMe canary_c2_gone_777", "--json"], { env: c2Env });
  const c2TargetId = JSON.parse(c2Target.stdout).data.memory.id as string;
  const concScript = `
    import { spawnSync } from "node:child_process";
    const [bin, target] = process.argv.slice(1);
    const procs = Array.from({ length: 10 }, (_, i) =>
      Bun.spawn([bin, "note", "Survivor_" + i + "_keep", "--json"], { stdout: "pipe", stderr: "pipe" })
    );
    const red = Bun.spawn([bin, "redact", target, "--json"], { stdout: "pipe", stderr: "pipe" });
    await Promise.all([...procs.map((p) => p.exited), red.exited]);
    const codes = await Promise.all(procs.map((p) => p.exited));
    const redCode = await red.exited;
    console.log(JSON.stringify({ codes, redCode }));
  `;
  const concRun = run("bun", ["-e", concScript, bloodBin, c2TargetId], { env: c2Env });
  must(concRun.status === 0, `C2 concurrent script failed: ${concRun.stderr}`);
  const concRes = JSON.parse(concRun.stdout);
  must(concRes.redCode === 0 && concRes.codes.every((c: number) => c === 0), `C2 concurrent status unexpected: ${concRun.stdout}`);
  const c2Count = run("sqlite3", [join(c2Store, "relembra.db"), "SELECT count(*) FROM memories WHERE text LIKE 'Survivor_%_keep' AND status='live';"]).stdout.trim();
  must(Number(c2Count) === 10, `C2 concurrent writes lost during redact: got ${c2Count}/10`);
  for (const sfx of ["", "-wal", "-shm"]) {
    const f = join(c2Store, `relembra.db${sfx}`);
    if (sfx !== "" && !existsSync(f)) continue;
    must(existsSync(f), `C2 expected store file missing: ${f}`);
    const data = readFileSync(f);
    must(!data.includes(Buffer.from("canary_c2_gone_777")), `C2 canary leaked in ${f}`);
  }

  // M4: Float cursor `s: 1.5` must be rejected by export --after; valid integer cursor `s: 1` must succeed
  const hashFn = (s: string) => {
    const framed = `${Buffer.byteLength(s, "utf8")}:${s}`;
    let h1 = 0x811c9dc5 >>> 0;
    let h2 = 0x9e3779b1 >>> 0;
    for (const b of Buffer.from(framed, "utf8")) {
      h1 = Math.imul((h1 ^ b) >>> 0, 0x01000193) >>> 0;
      h2 = Math.imul((h2 ^ b) >>> 0, 0x85ebca6b) >>> 0;
      h2 = ((h2 << 13) | (h2 >>> 19)) >>> 0;
    }
    return h1.toString(16).padStart(8, "0") + h2.toString(16).padStart(8, "0");
  };
  const validCur = "rlmc1_" + Buffer.from(JSON.stringify({ v: 1, s: 1, h: hashFn(c2Scope) })).toString("base64url");
  const m4Valid = run(bloodBin, ["export", "--after", validCur, "--json"], { env: c2Env });
  must(m4Valid.status === 0, `M4 valid integer cursor failed: status=${m4Valid.status} out=${m4Valid.stdout} err=${m4Valid.stderr}`);
  const floatCur = "rlmc1_" + Buffer.from(JSON.stringify({ v: 1, s: 1.5, h: hashFn(c2Scope) })).toString("base64url");
  const m4Out = run(bloodBin, ["export", "--after", floatCur, "--json"], { env: c2Env });
  must(m4Out.status !== 0, `M4 float cursor should be refused: ${m4Out.stdout}`);
  const m4Err = JSON.parse(m4Out.stdout);
  must(m4Err.error?.rule === "cursor:malformed", `M4 float cursor expected rule cursor:malformed, got ${m4Out.stdout}`);

  // M7: hook --unknown-flag must fail open with exit 0
  const m7Out = run(bloodBin, ["hook", "--unknown-flag"], { env: c2Env });
  must(m7Out.status === 0, `M7 hook --unknown-flag exited ${m7Out.status}: ${m7Out.stderr}`);
  console.log("PASS 10/11: Round-1 regressions (C1, C2, M4, M7)");

  // ------------------------------------------------------------------
  // 11. Round-2 regressions: H2 cascade redact, H3 supersede rules, M2 OptMem, M6 MCP batch, M7 bad budget
  // ------------------------------------------------------------------
  // H2: Cascading redaction import onto existing live root + summary must succeed and leave 0 live memories
  const h2Scope = "b3/h2";
  const h2Src = join(work, "h2-src");
  const h2Dst = join(work, "h2-dst");
  const h2SrcEnv = cleanEnv({ RELEMBRA_HOME: h2Src, RELEMBRA_SCOPE: h2Scope });
  const h2DstEnv = cleanEnv({ RELEMBRA_HOME: h2Dst, RELEMBRA_SCOPE: h2Scope });
  must(run(bloodBin, ["init"], { env: h2SrcEnv }).status === 0, "h2 src init failed");
  must(run(bloodBin, ["init"], { env: h2DstEnv }).status === 0, "h2 dst init failed");
  const h2RootId = JSON.parse(run(bloodBin, ["note", "H2 root cascade fact", "--json"], { env: h2SrcEnv }).stdout).data.memory.id as string;
  const h2SumId = JSON.parse(run(bloodBin, ["summarize", "H2 derived summary fact", "--of", `${h2RootId}@1`, "--json"], { env: h2SrcEnv }).stdout).data.memory.id as string;
  const h2Seed = run(bloodBin, ["export"], { env: h2SrcEnv });
  must(h2Seed.status === 0, "h2 seed export failed");
  const h2SeedFile = join(work, "h2-seed.jsonl");
  writeFileSync(h2SeedFile, h2Seed.stdout, "utf8");
  must(run(bloodBin, ["import", h2SeedFile, "--json"], { env: h2DstEnv }).status === 0, "h2 seed import failed");
  must(run(bloodBin, ["redact", h2RootId, "--json"], { env: h2SrcEnv }).status === 0, "h2 root redact failed");
  const h2CascadeExp = run(bloodBin, ["export"], { env: h2SrcEnv });
  must(h2CascadeExp.status === 0, "h2 cascade export failed");
  const h2CascadeFile = join(work, "h2-cascade.jsonl");
  writeFileSync(h2CascadeFile, h2CascadeExp.stdout, "utf8");
  const h2Imp = run(bloodBin, ["import", h2CascadeFile, "--json"], { env: h2DstEnv });
  must(h2Imp.status === 0, `H2 cascading redact import failed: out=${h2Imp.stdout} err=${h2Imp.stderr}`);
  const h2Live = run("sqlite3", [join(h2Dst, "relembra.db"), "SELECT count(*) FROM memories WHERE status='live';"]).stdout.trim();
  must(Number(h2Live) === 0, `H2 expected 0 live memories after cascade import, got ${h2Live}`);
  const h2Tombs = run("sqlite3", [join(h2Dst, "relembra.db"), `SELECT count(*) FROM tombstones WHERE id IN ('${h2RootId}','${h2SumId}');`]).stdout.trim();
  must(Number(h2Tombs) === 2, `H2 expected 2 tombstones, got ${h2Tombs}`);

  // H3: Supersede replay rejects retracted/summary replacements and persists pending-target supersede event
  const h3Scope = "b3/h3";
  const h3Store = join(work, "h3-store");
  const h3Env = cleanEnv({ RELEMBRA_HOME: h3Store, RELEMBRA_SCOPE: h3Scope });
  must(run(bloodBin, ["init"], { env: h3Env }).status === 0, "h3 init failed");
  const h3Live = JSON.parse(run(bloodBin, ["note", "H3 live target", "--json"], { env: h3Env }).stdout).data.memory.id as string;
  const h3Ret = JSON.parse(run(bloodBin, ["note", "H3 retracted repl", "--json"], { env: h3Env }).stdout).data.memory.id as string;
  must(run(bloodBin, ["retract", h3Ret, "--json"], { env: h3Env }).status === 0, "h3 retract failed");
  const h3Sum = JSON.parse(run(bloodBin, ["summarize", "H3 summary repl", "--of", `${h3Live}@1`, "--json"], { env: h3Env }).stdout).data.memory.id as string;

  const h3BadRet = join(work, "h3-bad-ret.jsonl");
  writeFileSync(h3BadRet, [
    JSON.stringify({ export: "relembra", format: 1, relembra: "0.2.0", scopes: [h3Scope] }),
    JSON.stringify({ format: 1, kind: "supersede", seq: 10, memoryId: h3Live, scope: h3Scope, principalId: "p", by: h3Ret }),
  ].join("\n") + "\n");
  const h3BadRetRes = run(bloodBin, ["import", h3BadRet, "--json"], { env: h3Env });
  must(h3BadRetRes.status !== 0 && JSON.parse(h3BadRetRes.stdout).error?.rule === "conflict", `H3 retracted replacement should conflict: ${h3BadRetRes.stdout}`);

  const h3BadSum = join(work, "h3-bad-sum.jsonl");
  writeFileSync(h3BadSum, [
    JSON.stringify({ export: "relembra", format: 1, relembra: "0.2.0", scopes: [h3Scope] }),
    JSON.stringify({ format: 1, kind: "supersede", seq: 11, memoryId: h3Live, scope: h3Scope, principalId: "p", by: h3Sum }),
  ].join("\n") + "\n");
  const h3BadSumRes = run(bloodBin, ["import", h3BadSum, "--json"], { env: h3Env });
  must(h3BadSumRes.status !== 0 && JSON.parse(h3BadSumRes.stdout).error?.rule === "malformed", `H3 summary replacement should be malformed: ${h3BadSumRes.stdout}`);

  const h3PendingFile = join(work, "h3-pending.jsonl");
  writeFileSync(h3PendingFile, [
    JSON.stringify({ export: "relembra", format: 1, relembra: "0.2.0", scopes: [h3Scope] }),
    JSON.stringify({ format: 1, kind: "note", seq: 1, memoryId: "p-old-1", scope: h3Scope, principalId: "p", pinned: false, redacted: true }),
    JSON.stringify({ format: 1, kind: "note", seq: 2, memoryId: "p-new-1", scope: h3Scope, principalId: "p", pinned: false, redacted: true }),
    JSON.stringify({ format: 1, kind: "supersede", seq: 3, memoryId: "p-old-1", scope: h3Scope, principalId: "p", by: "p-new-1" }),
    JSON.stringify({ format: 1, kind: "redact", seq: 4, memoryId: "p-old-1", scope: h3Scope, cause: "request", principalId: "p" }),
    JSON.stringify({ format: 1, kind: "redact", seq: 5, memoryId: "p-new-1", scope: h3Scope, cause: "request", principalId: "p" }),
  ].join("\n") + "\n");
  const h3PendRes = run(bloodBin, ["import", h3PendingFile, "--json"], { env: h3Env });
  must(h3PendRes.status === 0, `H3 pending supersede import failed: ${h3PendRes.stdout} ${h3PendRes.stderr}`);
  const h3SupCnt = run("sqlite3", [join(h3Store, "relembra.db"), "SELECT count(*) FROM events WHERE kind='supersede' AND memory_id='p-old-1';"]).stdout.trim();
  must(Number(h3SupCnt) === 1, `H3 expected pending supersede event persisted, got ${h3SupCnt}`);

  // M2: OptMem rejects embedded NUL / embedded newline and adopts legacy width=0 checkpoint
  const m2Scope = "b3/m2";
  const m2Store = join(work, "m2-store");
  const m2Env = cleanEnv({ RELEMBRA_HOME: m2Store, RELEMBRA_SCOPE: m2Scope });
  must(run(bloodBin, ["init"], { env: m2Env }).status === 0, "m2 init failed");
  const omNulDir = join(work, "om-nul"); mkdirSync(omNulDir, { recursive: true });
  writeFileSync(join(omNulDir, "LOG.txt"), Buffer.from("abc\0de  \n"));
  const omNulRes = run(bloodBin, ["import", "--optmem", omNulDir, "--json"], { env: m2Env });
  must(omNulRes.status !== 0 && JSON.parse(omNulRes.stdout).error?.rule === "not-optmem", `M2 embedded NUL should fail: ${omNulRes.stdout}`);

  const omNlDir = join(work, "om-nl"); mkdirSync(omNlDir, { recursive: true });
  writeFileSync(join(omNlDir, "LOG.txt"), "abcdef\nab\ncd\n");
  const omNlRes = run(bloodBin, ["import", "--optmem", omNlDir, "--json"], { env: m2Env });
  must(omNlRes.status !== 0 && JSON.parse(omNlRes.stdout).error?.rule === "not-optmem", `M2 embedded newline should fail: ${omNlRes.stdout}`);

  const omOkDir = join(work, "om-ok"); mkdirSync(omOkDir, { recursive: true });
  writeFileSync(join(omOkDir, "LOG.txt"), "alpha   \nbeta    \n");
  const omOk1 = run(bloodBin, ["import", "--optmem", omOkDir, "--json"], { env: m2Env });
  must(omOk1.status === 0 && JSON.parse(omOk1.stdout).data.imported === 2, `M2 initial OptMem import failed: ${omOk1.stdout}`);
  must(run("sqlite3", [join(m2Store, "relembra.db"), "UPDATE import_checkpoints SET width = 0;"]).status === 0, "M2 legacy width=0 setup failed");
  writeFileSync(join(omOkDir, "LOG.txt"), "alpha   \nbeta    \ngamma   \n");
  const omOk2 = run(bloodBin, ["import", "--optmem", omOkDir, "--json"], { env: m2Env });
  must(omOk2.status === 0, `M2 legacy width=0 adopt failed: ${omOk2.stdout}`);
  const omOk2Data = JSON.parse(omOk2.stdout).data;
  must(omOk2Data.imported === 1 && omOk2Data.skipped === 2, `M2 unexpected counts: ${omOk2.stdout}`);
  const omWidth = run("sqlite3", [join(m2Store, "relembra.db"), "SELECT width FROM import_checkpoints LIMIT 1;"]).stdout.trim();
  must(Number(omWidth) === 9, `M2 expected checkpoint width updated to 9, got ${omWidth}`);

  // M6: MCP 2025-03-26 batch limit of 64 and same-batch cancellation
  const overBatch = Array.from({ length: 65 }, (_, i) => ({ jsonrpc: "2.0", id: i + 1, method: "ping", params: {} }));
  const cancelBatch = [
    { jsonrpc: "2.0", id: 10, method: "ping", params: {} },
    { jsonrpc: "2.0", id: 11, method: "ping", params: {} },
    { jsonrpc: "2.0", method: "notifications/cancelled", params: { requestId: 11 } },
  ];
  const m6In = [
    JSON.stringify({ jsonrpc: "2.0", id: 1, method: "initialize", params: { protocolVersion: "2025-03-26", capabilities: {}, clientInfo: { name: "t", version: "1" } } }),
    JSON.stringify(overBatch),
    JSON.stringify(cancelBatch),
  ].join("\n") + "\n";
  const m6Out = run(bloodBin, ["mcp"], { env: m2Env, input: m6In });
  must(m6Out.status === 0, `M6 mcp exited ${m6Out.status}: ${m6Out.stderr}`);
  const m6Lines = m6Out.stdout.trim().split("\n").map((l) => JSON.parse(l));
  must(m6Lines.length === 3, `M6 expected 3 MCP responses, got ${m6Lines.length}: ${m6Out.stdout}`);
  must(m6Lines[1].error?.code === -32600 && m6Lines[1].error?.data?.maxBatch === 64, `M6 expected maxBatch 64 error: ${JSON.stringify(m6Lines[1])}`);
  must(Array.isArray(m6Lines[2]) && m6Lines[2].length === 1 && m6Lines[2][0].id === 10, `M6 cancellation failed: ${JSON.stringify(m6Lines[2])}`);

  // M7: hook --budget=notanumber must exit 0, emit empty stdout, and emit exactly 1 stderr line
  const m7BadBud = run(bloodBin, ["hook", "--budget=notanumber"], { env: m2Env });
  const m7ErrLines = m7BadBud.stderr.trim().split("\n").filter(Boolean);
  must(m7BadBud.status === 0 && m7BadBud.stdout === "" && m7ErrLines.length === 1,
    `M7 bad budget unexpected: status=${m7BadBud.status} out=${JSON.stringify(m7BadBud.stdout)} err=${JSON.stringify(m7BadBud.stderr)}`);
  console.log("PASS 11/12: Round-2 regressions (H2, H3, M2, M6, M7)");

  // ------------------------------------------------------------------
  // 12. Persistent MCP connection reuse (external writes/redaction/WAL scrub/refusals) + wake parity
  // ------------------------------------------------------------------
  const pScope = "b3/persist";
  const pStore = join(work, "persist-store");
  const pEnv = cleanEnv({ RELEMBRA_HOME: pStore, RELEMBRA_SCOPE: pScope });
  must(run(bloodBin, ["init"], { env: pEnv }).status === 0, "persist init failed");
  const pScript = `
    import { readFileSync, existsSync, chmodSync } from "node:fs";
    import { join } from "node:path";
    const [bloodBin, store] = process.argv.slice(1);
    const proc = Bun.spawn([bloodBin, "mcp"], { stdin: "pipe", stdout: "pipe", stderr: "pipe" });
    const reader = proc.stdout.getReader();
    const dec = new TextDecoder();
    let buf = "";
    const nextLine = async () => {
      for (;;) {
        const nl = buf.indexOf("\\n");
        if (nl >= 0) { const ln = buf.slice(0, nl); buf = buf.slice(nl + 1); return JSON.parse(ln); }
        const { value, done } = await reader.read();
        if (done) throw new Error("mcp stdout closed early");
        buf += dec.decode(value, { stream: true });
      }
    };
    const meta = { "io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {} };
    const call = async (id, name, args) => {
      proc.stdin.write(JSON.stringify({ jsonrpc: "2.0", id, method: "tools/call", params: { name, arguments: args, _meta: meta } }) + "\\n");
      await proc.stdin.flush();
      return await nextLine();
    };
    const cli = async (...args) => {
      const p = Bun.spawn([bloodBin, ...args, "--json"], { stdout: "pipe", stderr: "pipe" });
      const out = await new Response(p.stdout).text();
      const code = await p.exited;
      if (code !== 0) throw new Error("cli failed: " + args.join(" ") + " -> " + out);
      return JSON.parse(out).data;
    };
    const n1 = await call(1, "note", { text: "Persistent base alpha_p1" });
    if (!n1.result?.structuredContent?.memoryId) throw new Error("n1 failed");
    const f1 = await call(2, "find", { query: "alpha_p1" });
    if (!JSON.stringify(f1).includes("alpha_p1")) throw new Error("f1 failed");
    const refused = await call(3, "note", { text: "Should fail", trust: "owner" });
    if (!refused.error && !refused.result?.isError) throw new Error("owner trust not refused");
    const ext = await cli("note", "External canary_p2_gone_888");
    const extId = ext.memory.id;
    const f2 = await call(4, "find", { query: "canary_p2_gone_888" });
    if (!JSON.stringify(f2).includes(extId)) throw new Error("persistent MCP missed external note");
    const f3 = await call(5, "find", { query: "canary_p2_gone_888" });
    if (!JSON.stringify(f3).includes(extId)) throw new Error("repeat MCP find failed");
    const w1 = await call(6, "wake", {});
    if (!JSON.stringify(w1).includes("alpha_p1")) throw new Error("wake failed");
    await cli("redact", extId);
    const chk = await cli("check");
    if (chk.walScrubPending) throw new Error("idle MCP blocked WAL scrub");
    for (const sfx of ["", "-wal", "-shm"]) {
      const fp = join(store, "relembra.db" + sfx);
      if (!existsSync(fp)) continue;
      if (readFileSync(fp).includes(Buffer.from("canary_p2_gone_888"))) throw new Error("canary leaked in " + fp);
    }
    const f4 = await call(7, "find", { query: "canary_p2_gone_888" });
    if (f4.error || !f4.result || f4.result.isError) throw new Error("f4 returned error: " + JSON.stringify(f4));
    const f4Content = f4.result.content;
    if (!Array.isArray(f4Content) || f4Content.length === 0 || typeof f4Content[0]?.text !== "string") {
      throw new Error("f4 missing text content: " + JSON.stringify(f4));
    }
    const f4Text = f4Content[0].text;
    if (f4Text.includes(extId) || f4Text.includes("canary_p2_gone_888")) {
      throw new Error("persistent MCP served redacted memory: " + f4Text);
    }
    // Unconditional sidecar/dir mode check on every acquisition, without changing data_version.
    const walPath = join(store, "relembra.db-wal");
    const targetModePath = existsSync(walPath) ? walPath : store;
    const origMode = targetModePath === store ? 0o700 : 0o600;
    chmodSync(targetModePath, targetModePath === store ? 0o755 : 0o644);
    const badMode = await call(8, "find", { query: "alpha_p1" });
    chmodSync(targetModePath, origMode);
    if (!badMode.error && !badMode.result?.isError) throw new Error("loose mode was not refused: " + JSON.stringify(badMode));
    const n2 = await call(9, "note", { text: "Survivor after redact beta_p3" });
    if (!n2.result?.structuredContent?.memoryId) throw new Error("n2 failed after mode recovery");
    proc.stdin.end();
    const exit = await proc.exited;
    if (exit !== 0) throw new Error("mcp exit " + exit);
    console.log("ok");
  `;
  const pRun = run("bun", ["-e", pScript, bloodBin, pStore], { env: pEnv });
  must(pRun.status === 0 && pRun.stdout.trim() === "ok", `persistent MCP test failed: ${pRun.stdout} ${pRun.stderr}`);

  // Wake parity with pinned, normal, untrusted, XML-escaped IDs, UTF-8 IDs, duplicate seq, tight budgets
  const wScope = "b3/wake";
  const wTs = join(work, "wake-ts");
  const wBl = join(work, "wake-bl");
  const wTsEnv = cleanEnv({ RELEMBRA_HOME: wTs, RELEMBRA_SCOPE: wScope });
  const wBlEnv = cleanEnv({ RELEMBRA_HOME: wBl, RELEMBRA_SCOPE: wScope });
  must(run(tsBin, ["init"], { env: wTsEnv }).status === 0, "wake ts init failed");
  // Insert id-pin-2 and id-norm-café first so position ASC disagrees with id ASC (exercises tie-breaker).
  const seedRows = [
    ["id-pin-2", 10, 1, "agent", "Pinned tie beta"],
    ["id-pin-1", 10, 1, "agent", "Pinned alpha & <tag>"],
    ["id-norm-café", 5, 0, "agent", "Normal UTF-8 id"],
    ["id-norm-1", 5, 0, "agent", "Normal one"],
    ["id-unt-1", 99, 1, "untrusted", "Untrusted pinned goes last"],
    ["id-a&b", 7, 0, "agent", "Escaped id row"],
  ] as const;
  for (const [id, seq, pin, trust, text] of seedRows) {
    const prov = JSON.stringify({ agent: "t", harness: "cli", model: "m", host: "h", trust, opId: `op-${id}` });
    const sql = `INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status) VALUES ('${id}', '${wScope}', ${seq}, ${pin}, 1700000000000, 1, '${text}', 1700000000000, '${prov}', 'live');`;
    must(run("sqlite3", [join(wTs, "relembra.db"), sql]).status === 0, `seed ${id} failed`);
  }
  must(run("cp", ["-R", wTs, wBl]).status === 0, "copy wake store failed");
  for (const bud of [14, 15, 35, 80, 84, 150, 260, 420, 700, 9500]) {
    const tw = run(tsBin, ["wake", "--budget", String(bud), "--json"], { env: wTsEnv });
    const bw = run(bloodBin, ["wake", "--budget", String(bud), "--json"], { env: wBlEnv });
    must(tw.status === 0 && bw.status === 0, `wake bud=${bud} failed: ts=${tw.status} bl=${bw.status}`);
    must(bw.stdout === tw.stdout, `wake parity mismatch at budget=${bud}:\nTS: ${tw.stdout}\nBL: ${bw.stdout}`);
  }
  // Wake summary + covered source + untrusted summary ordering parity against TS beta.23
  const wsScope = "b3/wake-sum";
  const wsTs = join(work, "wakesum-ts");
  const wsBl = join(work, "wakesum-bl");
  const wsTsEnv = cleanEnv({ RELEMBRA_HOME: wsTs, RELEMBRA_SCOPE: wsScope });
  const wsBlEnv = cleanEnv({ RELEMBRA_HOME: wsBl, RELEMBRA_SCOPE: wsScope });
  must(run(tsBin, ["init"], { env: wsTsEnv }).status === 0, "wakesum init failed");
  const sumSrcId = JSON.parse(run(tsBin, ["note", "Covered source fact", "--json"], { env: wsTsEnv }).stdout).data.memory.id as string;
  const recentId = JSON.parse(run(tsBin, ["note", "Uncovered recent fact", "--json"], { env: wsTsEnv }).stdout).data.memory.id as string;
  must(run(tsBin, ["summarize", "Agent summary covering source", "--of", `${sumSrcId}@1`, "--json"], { env: wsTsEnv }).status === 0, "wakesum summarize failed");
  must(run(tsBin, ["summarize", "Untrusted summary cannot displace", "--of", `${recentId}@1`, "--trust", "untrusted", "--json"], { env: wsTsEnv }).status === 0, "wakesum untrusted summarize failed");
  must(run("cp", ["-R", wsTs, wsBl]).status === 0, "copy wakesum store failed");
  for (const bud of [80, 180, 320, 9500]) {
    const tw = run(tsBin, ["wake", "--budget", String(bud), "--json"], { env: wsTsEnv });
    const bw = run(bloodBin, ["wake", "--budget", String(bud), "--json"], { env: wsBlEnv });
    must(tw.status === 0 && bw.status === 0, `wakesum bud=${bud} failed: ts=${tw.status} bl=${bw.status}`);
    must(bw.stdout === tw.stdout, `wakesum parity mismatch at budget=${bud}:\nTS: ${tw.stdout}\nBL: ${bw.stdout}`);
  }
  // UTF-16 tie-break parity: U+1F600 (D83D DE00) must sort before U+E000 even though UTF-8 puts E000 first.
  const wuScope = "b3/wake-u16";
  const wuTs = join(work, "wakeu16-ts");
  const wuBl = join(work, "wakeu16-bl");
  const wuTsEnv = cleanEnv({ RELEMBRA_HOME: wuTs, RELEMBRA_SCOPE: wuScope });
  const wuBlEnv = cleanEnv({ RELEMBRA_HOME: wuBl, RELEMBRA_SCOPE: wuScope });
  must(run(tsBin, ["init"], { env: wuTsEnv }).status === 0, "wakeu16 init failed");
  const u16Rows = [
    ["id-\uE000", 10, "BMP PUA inserted first"],
    ["id-\u{1F600}", 10, "Astral emoji sorts first in UTF-16"],
  ] as const;
  for (const [id, seq, text] of u16Rows) {
    const prov = JSON.stringify({ agent: "t", harness: "cli", model: "m", host: "h", trust: "agent", opId: `op-${id}` });
    const sql = `INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status) VALUES ('${id}', '${wuScope}', ${seq}, 0, 1700000000000, 1, '${text}', 1700000000000, '${prov}', 'live');`;
    must(run("sqlite3", [join(wuTs, "relembra.db"), sql]).status === 0, `seed u16 failed`);
  }
  must(run("cp", ["-R", wuTs, wuBl]).status === 0, "copy wakeu16 store failed");
  for (const bud of [80, 9500]) {
    const tw = run(tsBin, ["wake", "--budget", String(bud), "--json"], { env: wuTsEnv });
    const bw = run(bloodBin, ["wake", "--budget", String(bud), "--json"], { env: wuBlEnv });
    must(tw.status === 0 && bw.status === 0, `wakeu16 bud=${bud} failed: ts=${tw.status} bl=${bw.status}`);
    must(bw.stdout === tw.stdout, `wakeu16 parity mismatch at budget=${bud}:\nTS: ${tw.stdout}\nBL: ${bw.stdout}`);
  }
  // Corrupt trailing-row metadata must fail wake even after the index phase overflows into validate.
  for (const [label, colSql] of [
    ["bad-at", `INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status) VALUES ('id-bad-at', '${wScope}', 1, 0, 1700000000000, 1, 'Out of range date', 9999999999999999, '{"agent":"t","harness":"cli","model":"m","host":"h","trust":"agent","opId":"op-bad-at"}', 'live');`],
    ["bad-id-len", `INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status) VALUES ('${"x".repeat(129)}', '${wScope}', 1, 0, 1700000000000, 1, 'Overlong id', 1700000000000, '{"agent":"t","harness":"cli","model":"m","host":"h","trust":"agent","opId":"op-bad-id"}', 'live');`],
  ] as const) {
    const bt = join(work, `wake-${label}-ts`);
    const bb = join(work, `wake-${label}-bl`);
    must(run("cp", ["-R", wTs, bt]).status === 0, `copy ${label} ts failed`);
    must(run("sqlite3", [join(bt, "relembra.db"), colSql]).status === 0, `seed ${label} failed`);
    must(run("cp", ["-R", bt, bb]).status === 0, `copy ${label} bl failed`);
    const tw = run(tsBin, ["wake", "--budget", "84", "--json"], { env: cleanEnv({ RELEMBRA_HOME: bt, RELEMBRA_SCOPE: wScope }) });
    const bw = run(bloodBin, ["wake", "--budget", "84", "--json"], { env: cleanEnv({ RELEMBRA_HOME: bb, RELEMBRA_SCOPE: wScope }) });
    must(tw.status !== 0 && bw.status !== 0, `${label} was not refused: ts=${tw.status} bl=${bw.status}`);
  }
  console.log("PASS 12/12: persistent MCP reuse + mode check + WAL scrub + wake phases/summary/u16/validate parity");

  console.log(JSON.stringify({ ok: true, passed: 12, total: 12, liveMemories: tsCount }));
} finally {
  rmSync(work, { recursive: true, force: true });
}
