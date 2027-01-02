// Measures Relembra's implementations against each other and records the raw samples. Blood and
// TypeScript are the released binaries. Rust is site/tools/rust, built only for this comparison.
//
//   node site/tools/bench.mjs --out site/data/bench.json \
//     --impl blood=/path/relembra-darwin-arm64,<sha256> \
//     --impl ts=/path/relembra-darwin-arm64,<sha256> \
//     --impl rust=/path/relembra-rust-bench,<sha256>
//
// The first one creates the store. Before anything is timed, all must give the same search results
// and the same wake-up. Afterwards every store must hold the same number of notes and pass the
// integrity check of every implementation.
//
// Every implementation runs the same command line on its own copy of one synthetic store, with an
// empty environment. Runs are interleaved and the order inside a round rotates, so a load spike
// lands on everyone. A further implementation is one more --impl: the page draws what is in the file.
import { spawn, spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { cpSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { cpus, loadavg, release, tmpdir, totalmem } from "node:os";
import { join, resolve } from "node:path";
import { seed } from "../../scripts/benchmark-store.mjs";

const NAMES = { blood: "Blood", ts: "TypeScript", rust: "Rust" };
/** Builds with the measured commands only. The page does not compare their size. */
const PARTIAL = new Set(["rust"]);
const SCOPE = "bench/synthetic";
const args = process.argv.slice(2);
const opt = (name, fallback) => {
  const i = args.indexOf(`--${name}`);
  return i < 0 ? fallback : args[i + 1];
};
const out = resolve(opt("out", "bench.json"));
const RUNS = Number(opt("runs", "60"));
const WARM = Number(opt("warm", "300"));
const SIZES = opt("sizes", "1000,20000").split(",").map(Number);

const impls = args.flatMap((a, i) => (a === "--impl" ? [args[i + 1]] : [])).map((spec) => {
  const [id, rest] = spec.split(/=(.*)/s);
  const [path, want] = rest.split(",");
  const bin = resolve(path);
  const sha256 = createHash("sha256").update(readFileSync(bin)).digest("hex");
  if (sha256 !== want) throw new Error(`${id}: sha256 ${sha256} is not the expected ${want}`);
  return { id, name: NAMES[id] ?? id, bin, sha256, bytes: statSync(bin).size };
});
if (impls.length < 2) throw new Error("give at least two --impl id=path,sha256");

const root = mkdtempSync(join(tmpdir(), "relembra-site-bench-"));
const envFor = (home) => ({ HOME: root, PATH: "/usr/bin:/bin", RELEMBRA_HOME: home, RELEMBRA_SCOPE: SCOPE });
const round3 = (x) => Math.round(x * 1000) / 1000;

function stats(samples) {
  const s = [...samples].sort((a, b) => a - b);
  const at = (q) => s[Math.min(s.length - 1, Math.floor(s.length * q))];
  return { n: s.length, min: round3(s[0]), median: round3(at(0.5)), p95: round3(at(0.95)), max: round3(s.at(-1)) };
}

function run(impl, home, argv) {
  const t0 = performance.now();
  const r = spawnSync(impl.bin, argv, { env: envFor(home), encoding: "utf8", cwd: root });
  const ms = performance.now() - t0;
  if (r.status !== 0) throw new Error(`${impl.id} ${argv.join(" ")}: exit ${r.status} ${r.stdout} ${r.stderr}`);
  return { ms, stdout: r.stdout };
}

/** One MCP stdio session, newline-delimited JSON-RPC. */
function session(impl, home) {
  const started = performance.now();
  const p = spawn(impl.bin, ["mcp"], { env: envFor(home), cwd: root, stdio: ["pipe", "pipe", "pipe"] });
  const waiting = new Map();
  let buf = "";
  let err = "";
  p.stderr.on("data", (d) => (err += d));
  p.stdout.on("data", (d) => {
    buf += d;
    for (let k = buf.indexOf("\n"); k >= 0; k = buf.indexOf("\n")) {
      const line = buf.slice(0, k);
      buf = buf.slice(k + 1);
      if (!line.trim()) continue;
      const m = JSON.parse(line);
      waiting.get(m.id)?.(m);
      waiting.delete(m.id);
    }
  });
  let id = 0;
  const send = (msg) => p.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", ...msg })}\n`);
  const call = (method, params) =>
    new Promise((ok, bad) => {
      const n = ++id;
      const timer = setTimeout(() => bad(new Error(`${impl.id} ${method}: no reply in 20 s ${err}`)), 20_000);
      waiting.set(n, (m) => {
        clearTimeout(timer);
        if (m.error || m.result?.isError) bad(new Error(`${impl.id} ${method}: ${JSON.stringify(m)}`));
        else ok(m.result);
      });
      send({ id: n, method, params });
    });
  return {
    pid: p.pid,
    call,
    async open() {
      const hello = await call("initialize", { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: { name: "bench", version: "1" } });
      const ms = performance.now() - started;
      send({ method: "notifications/initialized" });
      return { ms, protocol: hello.protocolVersion };
    },
    close: () => new Promise((ok) => {
      p.on("exit", ok);
      p.stdin.end();
      setTimeout(() => p.kill(), 1000).unref();
    }),
  };
}

/** Fails unless every store gives the same answer, read by its own implementation or all by one. */
function agree(what, homes, argv, part, reader) {
  const said = impls.map((i) => JSON.stringify(part(JSON.parse(run(reader ?? i, homes[i.id], argv).stdout).data)));
  if (new Set(said).size !== 1 || said[0] === "[]") throw new Error(`implementations disagree on ${what}: ${said.map((t) => t.slice(0, 300)).join(" | ")}`);
}

const rows = [];
const load = () => loadavg().map((x) => Math.round(x * 100) / 100);
function record(row, samples, before) {
  const results = impls.map(({ id }) => ({ id, ...stats(samples[id]), samples: samples[id].map(round3) }));
  rows.push({ ...row, load: { before, after: load() }, results });
  const line = results.map((r) => `${r.id} ${r.median} (p95 ${r.p95})`).join("  ");
  console.error(`${row.id.padEnd(24)} ${line} ${row.unit}  load ${before[0]}`);
}
const empty = () => Object.fromEntries(impls.map((i) => [i.id, []]));
const order = (r) => impls.map((_, i) => impls[(i + r) % impls.length]);

function cold(row, argv, homes, runs = RUNS) {
  const before = load();
  const samples = empty();
  for (const impl of impls) run(impl, homes[impl.id], argv(-1)); // fill the file cache, not counted
  for (let r = 0; r < runs; r++) for (const impl of order(r)) samples[impl.id].push(run(impl, homes[impl.id], argv(r)).ms);
  record({ ...row, kind: "cold", unit: "ms", command: `relembra ${argv(0).join(" ")}` }, samples, before);
}

try {
  for (const impl of impls) impl.version = run(impl, join(root, "none"), ["--version"]).stdout.trim().replace(/^relembra /, "");

  const start = join(root, "start");
  cold({ id: "start", memories: 0 }, () => ["--version"], Object.fromEntries(impls.map((i) => [i.id, start])));

  for (const memories of SIZES) {
    const base = join(root, `store-${memories}`);
    run(impls[0], base, ["init"]);
    seed(base, memories, SCOPE);
    const homes = {};
    for (const impl of impls) {
      homes[impl.id] = join(root, `${impl.id}-${memories}`);
      cpSync(base, homes[impl.id], { recursive: true });
      const check = JSON.parse(run(impl, homes[impl.id], ["check", "--json"]).stdout);
      if (check.ok === false) throw new Error(`${impl.id}: seeded store fails check`);
    }
    agree("find", homes, ["find", "harbor", "--json"], (d) => d.results.map((r) => [r.memory.id, r.memory.revision.text, r.score]));
    agree("wake", homes, ["wake", "--json"], (d) => [d.memoryIds, d.text]);

    cold({ id: `wake-${memories}`, memories }, () => ["wake", "--json"], homes);
    cold({ id: `find-${memories}`, memories }, () => ["find", "harbor", "--json"], homes);
    cold({ id: `note-${memories}`, memories }, (r) => ["note", `synthetic note ${memories} run ${r}`, "--json"], homes);

    // Peak resident memory of one cold search, from /usr/bin/time -l.
    {
      const before = load();
      const samples = empty();
      for (let r = 0; r < 9; r++)
        for (const impl of order(r)) {
          const t = spawnSync("/usr/bin/time", ["-l", impl.bin, "find", "harbor", "--json"], { env: envFor(homes[impl.id]), encoding: "utf8", cwd: root });
          samples[impl.id].push(Number(/(\d+)\s+maximum resident set size/.exec(t.stderr)[1]) / 1e6);
        }
      record({ id: `rss-find-${memories}`, memories, kind: "memory", unit: "MB", command: "relembra find harbor --json" }, samples, before);
    }

    // MCP: process start to the first reply, then calls on a process that stays up.
    {
      const before = load();
      const samples = empty();
      for (let r = 0; r < RUNS; r++)
        for (const impl of order(r)) {
          const s = session(impl, homes[impl.id]);
          const { ms, protocol } = await s.open();
          impl.protocol = protocol;
          samples[impl.id].push(ms);
          await s.close();
        }
      record({ id: `mcp-start-${memories}`, memories, kind: "cold", unit: "ms", command: "relembra mcp · initialize" }, samples, before);
    }
    {
      const open = {};
      const tools = {};
      for (const impl of impls) {
        open[impl.id] = session(impl, homes[impl.id]);
        await open[impl.id].open();
        const list = (await open[impl.id].call("tools/list", {})).tools.map((t) => t.name);
        tools[impl.id] = (end) => list.find((n) => n === end || n.endsWith(`_${end}`) || n.endsWith(`.${end}`));
      }
      const reply = await Promise.all(impls.map(async ({ id }) => {
        const result = await open[id].call("tools/call", { name: tools[id]("find"), arguments: { query: "harbor" } });
        return result.content[0].text;
      }));
      if (new Set(reply).size !== 1 || !reply[0].includes("<memory ")) throw Error("MCP find disagreement");
      for (const [tool, input] of [["find", () => ({ query: "harbor" })], ["note", (r) => ({ text: `synthetic mcp note ${memories} run ${r}` })]]) {
        const before = load();
        const samples = empty();
        for (let r = -20; r < WARM; r++)
          for (const impl of order(r + 20)) {
            const t0 = performance.now();
            await open[impl.id].call("tools/call", { name: tools[impl.id](tool), arguments: input(r) });
            if (r >= 0) samples[impl.id].push(performance.now() - t0);
          }
        record({ id: `mcp-${tool}-${memories}`, memories, kind: "warm", unit: "ms", command: `tools/call ${tools[impls[0].id](tool)}` }, samples, before);
      }
      const samples = empty();
      for (let r = 0; r < 5; r++)
        for (const impl of impls) samples[impl.id].push((Number(spawnSync("ps", ["-o", "rss=", "-p", String(open[impl.id].pid)], { encoding: "utf8" }).stdout) * 1024) / 1e6);
      record({ id: `rss-mcp-${memories}`, memories, kind: "memory", unit: "MB", command: `relembra mcp · ${2 * (WARM + 20)} calls` }, samples, load());
      for (const impl of impls) await open[impl.id].close();
    }
    for (const reader of impls) agree("the final count", homes, ["check", "--json"], (d) => [d.integrity, d.events, d.memories], reader);
  }

  const report = {
    format: 1,
    date: new Date().toISOString().slice(0, 10),
    script: "site/tools/bench.mjs",
    machine: { cpu: cpus()[0].model, cores: cpus().length, memory_gb: Math.round(totalmem() / 2 ** 30), os: `macOS ${spawnSync("sw_vers", ["-productVersion"], { encoding: "utf8" }).stdout.trim()}`, kernel: `Darwin ${release()}`, node: process.version },
    runs: { cold: RUNS, warm: WARM },
    implementations: impls.map(({ id, name, version, sha256, bytes, protocol }) => ({ id, name, version, partial: PARTIAL.has(id), sha256, bytes, protocol })),
    rows,
  };
  writeFileSync(out, `${JSON.stringify(report, null, 1).replace(/\[\s+([\d.,\s-]+?)\s+\]/g, (_, n) => `[${n.replace(/\s+/g, " ")}]`)}\n`);
  console.error(`wrote ${out}`);
} finally {
  rmSync(root, { recursive: true, force: true });
}
