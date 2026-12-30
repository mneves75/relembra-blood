// Exercise the public CLI against a disposable checkout and bot workspace.
// Run with node scripts/cli-parity.ts after building bin/relembra.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";

const bin = resolve(process.env.CLI_BIN ?? join(import.meta.dirname, "../bin/relembra"));
const home = mkdtempSync(join(tmpdir(), "relembra-cli-"));
try {
  for (const kind of process.argv.includes("--git-only") ? ["git"] : ["git", "bot"]) {
    const cwd = join(home, kind);
    mkdirSync(cwd);
    const store = join(home, kind + "-store");
    const env = {
      HOME: home, PATH: process.env.PATH, RELEMBRA_HOME: store,
      ...(kind === "bot" ? { RELEMBRA_SCOPE: "global", RELEMBRA_HANDOFF_KEY: "worker" } : {}),
    };
    if (kind === "git") assert.equal(spawnSync("git", ["init", "-q"], { cwd, env }).status, 0);

    function run(args: string[], status = 0) {
      const result = spawnSync(bin, [...args, "--json"], { cwd, env, encoding: "utf8", input: "" });
      assert.equal(result.status, status, JSON.stringify({ args, stdout: result.stdout, stderr: result.stderr }));
      return JSON.parse(result.stdout);
    }
    function reject(args: string[], status: number, code: string, rule?: string) {
      assert.deepEqual(run(args, status), { ok: false, error: { code, ...(rule && { rule }) } });
    }

    run(["init"]);
    reject(["handoff", "save", "draft", "--agent", ""], 1, "guard", "blank");
    reject(["handoff", "save", "draft", "--rev", ""], 1, "op-conflict");
    reject(["handoff", "save", "draft\rsecond"], 1, "guard", "multi-line");
    const { revision } = run(["handoff", "save", "draft", "--ttl", "60s"]).data;
    for (const args of [
      ["done", "--rev", revision, "--ttl", "1h"],
      ["done", "--rev", revision, "--agent", "worker"],
      ["take", "--rev", revision, "--ttl", "1h"],
      ["resume", "--rev", ""], ["resume", "--agent", ""], ["resume", "text"],
      ["save", "draft", "--ttl", "1€"],
    ]) reject(["handoff", ...args], 2, "usage", "bad-value");
    for (const action of ["take", "done"]) reject(["handoff", action], 2, "usage", "missing-value");
    assert.equal(run(["handoff", "resume"]).data.revision, revision);
    const db = new DatabaseSync(join(store, "handoffs", "active.db"));
    try {
      for (const expiresAt of [null, "wrong", "2030-01-01T00:00:00Z"]) {
        db.prepare("UPDATE active SET body=json_set(body,'$.expiresAt',?) WHERE revision=?").run(expiresAt, revision);
        reject(["handoff", "resume"], 3, "integrity");
        reject(["handoff", "take", "--rev", revision], 3, "integrity");
      }
    } finally {
      db.close();
    }
    run(["handoff", "done", "--rev", revision]);
    if (kind !== "git") continue;

    reject(["setup", "--agent", ""], 2, "usage", "bad-value");
    reject(["setup", "--agent", "codex\ncursor"], 2, "usage", "bad-value");
    assert.deepEqual(run(["setup", "--agent", " Codex ", "--agent", "CODEX"]), run(["setup", "--agent", "codex"]));
    reject(["audit", "--md", ""], 2, "usage", "bad-value");
    reject(["export", "--after", ""], 2, "invalid-argument", "cursor:malformed");
    reject(["note", "draft", "--pin", "--pin=x"], 2, "usage", "unexpected-value");
    reject(["note", "draft", "--agent", "x", "--agent"], 2, "usage", "missing-value");
    const id = run(["note", "first"]).data.memory.id;
    for (const args of [["note", "draft"], ["supersede", id, "draft"], ["summarize", "draft", "--of", id + "@1"]]) {
      reject([...args, "--trust", ""], 2, "usage", "bad-value");
      reject([...args, "--op-id", ""], 1, "provenance", "opId:blank");
    }
    for (const field of ["agent", "source", "harness", "model"]) {
      reject(["note", "draft", "--" + field, ""], 1, "provenance", field + ":blank");
    }
    reject(["summarize", "draft"], 2, "usage", "missing-value");
    for (const ref of ["", id + "@01", id + "@+1", id + "@1\n"]) {
      reject(["summarize", "draft", "--of", ref], 2, "usage", "bad-value");
    }
    reject(["summarize", "draft", "--of", id + "@1\n" + id + "@2"], 2, "invalid-argument", "memory-id:multi-line");
    for (const revision of [1, 2]) {
      reject(["summarize", "duplicate", "--of", id + "@1", "--of", id + "@" + revision], 2, "invalid-argument");
    }
    reject(["sweep"], 2, "usage", "missing-value");
    reject(["import", "file", "--optmem", "dir"], 2, "usage", "missing-argument");
    for (let i = 2; i <= 51; i++) run(["note", "sample " + i]);
    for (const command of ["recall", "pending"]) {
      assert.equal(run([command]).data.memories.length, 50);
      assert.equal(run([command, "--limit", "51"]).data.memories.length, 51);
    }
  }
} finally {
  rmSync(home, { recursive: true, force: true });
}
