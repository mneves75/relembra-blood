import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { seed } from "./benchmark-store.mjs";

const root = resolve(import.meta.dirname, "..");
const bloodBin = process.env.RELEMBRA_BINARY ?? join(root, "bin", "relembra");
const tsBin = process.env.TS_BIN ?? resolve(process.env.TS_ROOT ?? resolve(root, "../relembra"), "bin/relembra");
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
  const env = { PATH: process.env.PATH, HOME: dir, RELEMBRA_HOME: dir, RELEMBRA_SCOPE: scope };
  if (spawnSync(tsBin, ["init"], { env }).status !== 0) throw new Error("init failed");

  const TOTAL = 1000;
  seed(dir, TOTAL, scope);

  const bloodWake = measure(bloodBin, ["wake", "--json"], env, 25);
  const tsWake = measure(tsBin, ["wake", "--json"], env, 25);
  const bloodFind = measure(bloodBin, ["find", "harbor", "--json"], env, 25);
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
