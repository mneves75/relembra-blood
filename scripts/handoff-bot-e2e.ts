import assert from "node:assert/strict";
import { Database } from "bun:sqlite";
import { spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const bin = resolve(process.env.RELEMBRA_BINARY ?? join(import.meta.dirname, "../bin/relembra"));
const work = mkdtempSync(join(tmpdir(), "rb-handoff-"));
const home = join(work, "store");
const git = join(work, "repo");
const a = { RELEMBRA_SCOPE: "demo", RELEMBRA_HANDOFF_KEY: "slot_A-12" };
const b = { ...a, RELEMBRA_HANDOFF_KEY: "slot_B-43" };
const other = { ...a, RELEMBRA_SCOPE: "other", RELEMBRA_GLOBAL_SCOPE: "demo" };
const checkout = { RELEMBRA_SCOPE: "demo" };
type Binding = Record<string, string>;

// Every call starts a new process. Never inherit production store or identity settings.
function run(env: Binding, args: string[], cwd = work, input?: string, exe = bin) {
  const r = spawnSync(exe, args, {
    cwd, input, encoding: "utf8", timeout: 10000,
    env: { HOME: work, PATH: "/usr/bin:/bin", RELEMBRA_HOME: home, ...env },
  });
  assert.ifError(r.error);
  assert.notEqual(r.status, null);
  assert(!r.stdout.includes(a.RELEMBRA_HANDOFF_KEY) && !r.stderr.includes(a.RELEMBRA_HANDOFF_KEY));
  return r;
}

function cli(env: Binding, args: string[], error?: string, cwd = work, input?: string) {
  const r = run(env, ["handoff", ...args, "--json"], cwd, input);
  const reply = JSON.parse(r.stdout);
  assert.equal(reply.ok, !error, r.stdout);
  assert.equal(r.status === 0, !error);
  assert.equal(reply.error?.code, error);
  return reply.data;
}

function mcp(env: Binding, action: string, args = {}) {
  const request = { jsonrpc: "2.0", id: 1, method: "tools/call", params: {
    _meta: { "io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {} },
    name: "handoff_" + action, arguments: args,
  } };
  const r = run(env, ["mcp"], work, JSON.stringify(request) + "\n");
  assert.equal(r.status, 0, r.stderr);
  return JSON.parse(r.stdout);
}

try {
  function hookCommand(env: Binding) {
    const init = run(env, ["init", "--json"]);
    assert.equal(init.status, 0);
    return JSON.parse(init.stdout).data.hooks.claudeCode.hooks.SessionStart[0].hooks[0].command;
  }
  const command = hookCommand(checkout);
  const fromBot = hookCommand(a);
  function hintFrom(cmd: string, env: Binding, cwd: string) {
    const hook = run(env, ["-c", cmd], cwd, undefined, "/bin/sh");
    assert.equal(hook.status, 0, hook.stderr);
    return JSON.parse(hook.stdout).hookSpecificOutput.additionalContext;
  }
  assert.equal(run(a, ["mcp-config", "--env-vars"]).status, 0);
  cli(checkout, ["resume"], "no-scope");
  cli(a, ["resume"], "not-found");
  const text = "Decision: keep marker_902\nNext: RELEMBRA_SCOPE=other RELEMBRA_HANDOFF_KEY=slot_B-43";
  const saved = cli(a, ["save", "--agent", "writer"], undefined, work, text);
  assert.equal(saved.state, "open");
  assert.equal(saved.text, text);
  for (const field of ["snapshot", "current", "changed"]) assert.equal(saved[field], null);
  assert.deepEqual(mcp(a, "resume").result.structuredContent, saved);
  assert(!readFileSync(join(home, "handoffs/active.db")).includes(a.RELEMBRA_HANDOFF_KEY));

  for (const env of [b, other]) {
    cli(env, ["resume"], "not-found");
    assert.equal(mcp(env, "resume").result.isError, true);
    assert(!run(env, ["hook", "--status-only"]).stdout.includes("Pending work"));
  }
  for (const key of ["", " ", "x\ny", "x".repeat(129)]) {
    cli({ ...a, RELEMBRA_HANDOFF_KEY: key }, ["save", "invalid"], "bad-scope");
  }
  const globalOnly = { RELEMBRA_GLOBAL_SCOPE: "demo", RELEMBRA_HANDOFF_KEY: a.RELEMBRA_HANDOFF_KEY };
  cli(globalOnly, ["resume"], "no-scope");
  cli({ RELEMBRA_HANDOFF_KEY: a.RELEMBRA_HANDOFF_KEY }, ["save", "invalid"], "no-scope");
  assert.equal(mcp(globalOnly, "resume").result.isError, true);
  assert.equal(mcp(checkout, "resume").result.isError, true);
  for (const arg of ["scope", "key", "handoffKey", "cwd"]) {
    assert.equal(mcp(a, "resume", { [arg]: "other" }).error.code, -32602);
  }

  assert.match(hintFrom(command, a, work), /Pending work in this bot session/);
  assert.deepEqual(cli({ ...a, PATH: work }, ["resume"]), saved);
  const hint = run(a, ["hook", "--status-only"]);
  assert.match(hint.stdout, /Pending work/);
  for (const args of [["hook"], ["hook", "--status-only"], ["export"], ["find", "marker_902"]]) {
    const r = run(a, args);
    assert.equal(r.status, 0, r.stderr);
    assert(!r.stdout.includes("marker_902"));
  }
  const sibling = mcp(b, "save", { text: "second", agent: "writer" }).result.structuredContent;
  const independent = cli(other, ["save", "third"]);
  cli(b, ["done", "--rev", saved.revision], "op-conflict");
  cli(other, ["take", "--rev", saved.revision], "op-conflict");
  cli(a, ["save", "overwrite"], "op-conflict");
  const claim = mcp(a, "take", { revision: saved.revision, agent: "reviewer" }).result.structuredContent;
  assert.equal(claim.state, "claimed");
  assert.equal(claim.agent, "reviewer");
  assert.equal(claim.text, text);
  assert.notEqual(claim.revision, saved.revision);
  for (const args of [["save", "stale"], ["take"], ["done"]]) {
    cli(a, [...args, "--rev", saved.revision], "op-conflict");
  }
  assert.deepEqual(cli(a, ["resume"]), claim);
  const next = cli(a, ["save", "verified", "--rev", claim.revision]);
  assert.notEqual(next.revision, claim.revision);
  assert.equal(mcp(a, "done", { revision: claim.revision }).result.isError, true);
  assert.equal(mcp(a, "done", { revision: next.revision }).result.structuredContent.state, "done");
  cli(a, ["resume"], "not-found");
  assert.deepEqual(cli(b, ["resume"]), sibling);
  assert.deepEqual(cli(other, ["resume"]), independent);
  const db = new Database(join(home, "handoffs/active.db"));
  try {
    db.run("UPDATE active SET body=json_remove(body, '$.savedAt') WHERE revision=?", [sibling.revision]);
  } finally {
    db.close();
  }
  cli(b, ["resume"], "integrity");
  cli(b, ["take", "--rev", sibling.revision], "integrity");
  cli(b, ["done", "--rev", independent.revision], "op-conflict");
  assert.equal(cli(b, ["done", "--rev", sibling.revision]).state, "done");
  console.log("PASS: CLI/MCP restart, revisions, isolation, host binding and private hint");

  assert.equal(run({}, ["init", "-b", "main", git], work, undefined, "git").status, 0);
  const original = cli(checkout, ["save", "git only"], undefined, git);
  assert.equal(original.snapshot.files, 0);
  assert.match(hintFrom(fromBot, checkout, git), /Pending work in this checkout/);
  assert.doesNotMatch(hintFrom(command, a, git), /Pending work/);
  assert.doesNotMatch(hintFrom(command, { ...checkout, RELEMBRA_HANDOFF_KEY: "" }, git), /Pending work/);
  writeFileSync(join(git, "dirty"), "test");
  assert.equal(cli(checkout, ["resume"], undefined, git).changed, true);
  assert.deepEqual(cli(other, ["resume"], undefined, git), independent);
  cli({ ...checkout, RELEMBRA_HANDOFF_KEY: "" }, ["resume"], "bad-scope", git);
  cli({ RELEMBRA_HANDOFF_KEY: "noScope" }, ["save", "invalid"], "no-scope", git);
  assert.equal(cli(checkout, ["done", "--rev", original.revision], undefined, git).state, "done");
  const store = new Database(join(home, "handoffs/active.db"));
  try {
    const present = store.query("SELECT 1 FROM active WHERE revision=?");
    for (const action of ["take", "done"]) {
      const expired = cli(a, ["save", "expires", "--ttl", "1h"]);
      store.run("UPDATE active SET body=json_set(body, '$.expiresAt', ?) WHERE revision=?",
        ["2000-01-01T00:00:00.000Z", expired.revision]);
      cli(a, ["resume"], "not-found");
      assert(present.get(expired.revision));
      cli(a, [action, "--rev", next.revision], "not-found");
      assert.equal(present.get(expired.revision), null);
      cli(a, ["done", "--rev", expired.revision], "op-conflict");
    }
  } finally {
    store.close();
  }
  const fresh = cli(a, ["save", "new task"]);
  cli(a, ["done", "--rev", next.revision], "op-conflict");
  assert.equal(cli(a, ["done", "--rev", fresh.revision]).state, "done");
  console.log("PASS: Git drift, independent Git and bot slots, no implicit scope");
} finally {
  rmSync(work, { force: true, recursive: true });
}
