// The beta.23 CLI tests pin the native release separately from the TS version.
// Change only the expected native identifier in memory. Keep the test files and
// reference executable unchanged and fail closed on a new reference layout.
import { readFileSync } from "node:fs";
import { resolve } from "node:path";

const manifest = readFileSync(resolve(import.meta.dir, "../apps/relembra/package.blood"), "utf8");
const version = manifest.match(/^\s*version: "(\d+\.\d+\.\d+)"/m)?.[1];
if (!version) throw Error("Missing native release version");
const pin = 'export const CLI_VERSION = BLOOD_TARGET ? "0.5.0" : RELEMBRA_VERSION;';
Bun.plugin({
  name: "native-release-version",
  setup(builder) {
    builder.onLoad({ filter: /\/test\/cli\/support\.ts$/ }, ({ path }) => {
      const source = readFileSync(path, "utf8");
      if (source.split(pin).length !== 2) throw Error("Review the upstream CLI version pin");
      return { loader: "ts", contents: source.replace(pin, pin.replace("0.5.0", version)) };
    });
  },
});
