// macOS: BASELINE_BIN=/path/to/v0.6.0 TS_BIN=/path/to/beta.23 node scripts/compare-versions.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { seed } from "./benchmark-store.mjs";

const { BASELINE_BIN, TS_BIN, RELEMBRA_BINARY } = process.env;
if (!BASELINE_BIN || !TS_BIN) throw Error("Set BASELINE_BIN and TS_BIN to the two reference executables");
const bins = { baseline: resolve(BASELINE_BIN), candidate: resolve(RELEMBRA_BINARY ?? "bin/relembra") };
const home = mkdtempSync(join(tmpdir(), "rb-compare-"));
const scope = "bench/synthetic";
const env = { HOME: home, PATH: "/usr/bin:/bin", RELEMBRA_HOME: home, RELEMBRA_SCOPE: scope };

function run(bin, args) {
  const start = performance.now();
  const result = spawnSync(bin, args, { cwd: home, env, encoding: "utf8" });
  const ms = performance.now() - start;
  assert.equal(result.status, 0, result.stderr || result.stdout);
  return { ms, ...result };
}

function stats(samples) {
  const sorted = samples.toSorted((a, b) => a - b);
  const at = (q) => Number(sorted[Math.floor(q * sorted.length)].toFixed(3));
  return { median: at(0.5), p95: at(0.95) };
}

try {
  const ts = resolve(TS_BIN);
  const versions = [ts, ...Object.values(bins)].map((bin) => run(bin, ["--version"]).stdout.trim());
  for (const name of versions) console.log(name);
  const roundedScores = /^relembra 0\.5\.\d+$/.test(versions[1]);
  run(ts, ["init"]);
  seed(home, 20000, scope);
  // Keep the brief below the old 50-entry ceiling so both versions render the same bytes.
  for (const cmd of [
    ["find", "harbor"], ["find", "memory"], ["find", "memory entry harbor"], ["wake"],
    ["brief", "harbor", "--budget", "1024"], ["brief", "memory", "--budget", "1024"],
  ]) {
    const args = [...cmd, "--json"];
    const expected = JSON.parse(run(ts, args).stdout);
    assert.deepEqual(JSON.parse(run(bins.candidate, args).stdout), expected);
    const old = JSON.parse(run(bins.baseline, args).stdout);
    // 0.5.x rounded scores to 15 significant digits. Require the new binary to match every bit.
    const ids = (d) => d.data.results.map((hit) => hit.memory.id);
    if (roundedScores && cmd[0] === "find") assert.deepEqual(ids(old), ids(expected));
    else assert.deepEqual(old, expected);
    const samples = { baseline: [], candidate: [] };
    const rss = { baseline: [], candidate: [] };
    const order = Object.keys(bins);
    for (let i = -2; i < 30; i++) {
      for (const key of order.reverse()) {
        const { ms } = run(bins[key], args);
        if (i >= 0) samples[key].push(ms);
      }
    }
    for (let i = 0; i < 5; i++) {
      for (const key of order.reverse()) {
        const { stderr } = run("/usr/bin/time", ["-l", bins[key], ...args]);
        const bytes = /(\d+)\s+maximum resident set size/.exec(stderr);
        assert.ok(bytes, "expected macOS time -l peak resident size");
        rss[key].push(Number(bytes[1]) / 1e6);
      }
    }
    for (const key of order) console.log(cmd.join(" "), key, JSON.stringify({
      ms: stats(samples[key]), peakMB: stats(rss[key]).median,
    }));
  }
} finally {
  rmSync(home, { recursive: true, force: true });
}
