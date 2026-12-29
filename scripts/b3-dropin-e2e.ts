import { spawnSync } from "node:child_process";
import { chmodSync, mkdirSync, mkdtempSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join, resolve } from "node:path";

const root = resolve(import.meta.dirname, "..");
const bloodBin = join(root, "bin", "relembra");
const tsBin = process.env.TS_BIN ?? "/Users/mneves/.local/bin/relembra";
const agyHook = "/Users/mneves/.local/bin/relembra-agy-hook";
const simScript = "/Users/mneves/.local/bin/relembra-sim.ts";
const syncScript = "/Users/mneves/dev/fleet/agents/launchers/relembra-sync";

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
  // 9. Strictly read-only check on live ~/.relembra/relembra.db
  // ------------------------------------------------------------------
  const liveDb = join(homedir(), ".relembra", "relembra.db");
  const liveEnv = cleanEnv({ RELEMBRA_HOME: join(homedir(), ".relembra"), RELEMBRA_SCOPE: "global" });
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
  console.log(`PASS 9/9: live ~/.relembra read-only check (memories=${tsCount}, mtime unchanged)`);

  console.log(JSON.stringify({ ok: true, passed: 9, total: 9, liveMemories: tsCount }));
} finally {
  rmSync(work, { recursive: true, force: true });
}
