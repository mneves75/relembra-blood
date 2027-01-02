import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { seed } from "./benchmark-store.mjs";

const root = resolve(import.meta.dirname, "..");
const bloodBin = process.env.RELEMBRA_BINARY ?? join(root, "bin", "relembra");
const tsBin = process.env.TS_BIN ?? resolve(process.env.TS_ROOT ?? resolve(root, "../relembra"), "bin/relembra");
const scope = "b2/bench20k";
const dir = mkdtempSync(join(tmpdir(), "rb-bench20k-"));

function stats(samples) {
  const s = [...samples].sort((a, b) => a - b);
  return {
    min: Number(s[0].toFixed(2)),
    median: Number(s[Math.floor(s.length / 2)].toFixed(2)),
    p95: Number(s[Math.min(s.length - 1, Math.floor(s.length * 0.95))].toFixed(2)),
    max: Number(s[s.length - 1].toFixed(2)),
  };
}

function measureCold(cmd, args, env, runs = 25) {
  const out = [];
  for (let i = 0; i < runs; i++) {
    const t0 = performance.now();
    const res = spawnSync(cmd, args, { env, encoding: "utf8" });
    const dt = performance.now() - t0;
    if (res.status !== 0) throw new Error(`${cmd} failed: ${res.stdout} ${res.stderr}`);
    out.push(dt);
  }
  return stats(out);
}

try {
  const env = { PATH: process.env.PATH, HOME: dir, RELEMBRA_HOME: dir, RELEMBRA_SCOPE: scope };
  if (spawnSync(tsBin, ["init"], { env }).status !== 0) throw new Error("init failed");

  const TOTAL = 20000;
  seed(dir, TOTAL, scope);

  const warmRes = spawnSync(bloodBin, ["--bench-find", "harbor", "100"], { env, encoding: "utf8" });
  if (warmRes.status !== 0) throw new Error(`warm bench failed: ${warmRes.stdout} ${warmRes.stderr}`);
  const warm = JSON.parse(warmRes.stdout);
  if (!warm.ok || warm.hits !== 10 || warm.runs !== 100) throw Error("invalid warm search result");

  const coldBloodFind = measureCold(bloodBin, ["find", "harbor", "--json"], env, 25);
  const coldTsFind = measureCold(tsBin, ["find", "harbor", "--json"], env, 25);

  console.log(JSON.stringify({ corpus: TOTAL, warmBloodFindMs: warm, coldBloodFindMs: coldBloodFind, coldTsFindMs: coldTsFind }, null, 2));

  const md = [
    "# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)",
    "",
    "| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |",
    "| --- | --- | ---: | ---: | ---: | ---: | ---: |",
    `| Warm \`find harbor\` | \`relembra-blood\` (posting index) | ${warm.runs} | ${warm.minMs} | ${warm.medianMs} | ${warm.p95Ms} | ${warm.maxMs} |`,
    `| Cold \`find harbor\` | \`relembra-blood\` (release) | 25 | ${coldBloodFind.min} | ${coldBloodFind.median} | ${coldBloodFind.p95} | ${coldBloodFind.max} |`,
    `| Cold \`find harbor\` | \`relembra\` (Bun AOT) | 25 | ${coldTsFind.min} | ${coldTsFind.median} | ${coldTsFind.p95} | ${coldTsFind.max} |`,
    "",
    `Target warm \`find\` p95 <= 50 ms: **${warm.p95Ms <= 50 ? "PASS" : "FAIL"}** (${warm.p95Ms} ms).`,
    "",
  ].join("\n");
  writeFileSync(join(root, "BENCHMARK-B2.md"), md, "utf8");
} finally {
  rmSync(dir, { recursive: true, force: true });
}
