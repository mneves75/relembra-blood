// Compare the native CLI to the TypeScript oracle on the same synthetic SQLite snapshot.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, symlinkSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const root = resolve(import.meta.dir, "..");
const ts = resolve(process.env.TS_ROOT ?? join(root, "../relembra"), "src/cli/main.ts");
const native = process.env.RELEMBRA_BINARY ?? join(root, "bin/relembra");
const dir = mkdtempSync(join(tmpdir(), "rb-audit-"));
const env = { PATH: process.env.PATH, HOME: dir, RELEMBRA_HOME: join(dir, "store"),
  RELEMBRA_SCOPE: "z-project", RELEMBRA_GLOBAL_SCOPE: "a-global" };
function run(args: string[], oracle = false, fail = false) {
  const cmd = oracle ? [process.execPath, ts, ...args] : [native, ...args];
  const p = spawnSync(cmd[0]!, cmd.slice(1), { cwd: dir, env, encoding: "utf8" });
  assert.equal(p.status === 0, !fail, JSON.stringify([args,p.status,p.stdout,p.stderr]));
  return p.stdout;
}
const json = (...args: string[]) => JSON.parse(run([...args, "--json"])).data;
function compare() {
  const ref = JSON.parse(run(["audit", "--json"], true)).data;
  const md = join(dir, "out.md");
  const got = json("audit", "--md", md);
  assert.deepEqual(got, ref);
  const text = run(["audit"], true);
  assert.equal(run(["audit"]), text);
  assert.equal(readFileSync(md, "utf8"), text);
  return got;
}
try {
  json("init");
  for (const text of ["Billing service stores invoice totals in Postgres database.",
    "Billing service stores invoice totals in Postgres cluster.", "Yes, merged PR #42 as requested",
    "Ok, pode fazer o merge do PR #19", "Merged PRs require two approvals.", "Deploy this weekend",
    "APROVADO, PR #52 aprovado", "   Ship it   ", "ship item", "o de e a", "abc def ghi jkl", "abc def ghi mno"]) {
    json("note", text);
  }
  const first = compare();
  assert.equal(first.possibleOneTime.length, 5);
  assert.equal(first.overlapLeads.length, 2);
  for (const scope of ["other", "a-global", "z-project"]) {
    env.RELEMBRA_SCOPE = scope;
    for (let n = 0; n < 7; n++) json("note", "Configuração de serviços São Paulo");
    json("note", "fechei a issue");
  }
  const { memory } = json("note", "merge branch");
  json("retract", memory.id);
  const capped = compare();
  assert.equal(capped.overlapLeads.length, 20);
  assert.equal(capped.possibleOneTime.length, 7);
  const link = join(dir, "link");
  symlinkSync(join(dir, "out.md"), link);
  run(["audit", "--md", link], false, true);
  run(["audit", "--md", join(dir, "missing", "out")], false, true);
  console.log("audit parity passed (JSON, Markdown, scopes, lifecycle, top 20, unsafe outputs)");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
