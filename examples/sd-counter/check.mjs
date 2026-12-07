// Host conformance example for the checked-in Pocket Counter package.
// Run with Node.js from any working directory.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFile } from "node:fs/promises";

const root = new URL("./DAYLIGHT/APPS/org.example.counter/", import.meta.url);
const manifest = JSON.parse(await readFile(new URL("manifest.json", root), "utf8"));
assert.equal(manifest.abi, 1);
assert.deepEqual(manifest.permissions, []);
assert.equal(manifest.entry, "main.wasm");
const bytes = await readFile(new URL(manifest.entry, root));
assert.equal(createHash("sha256").update(bytes).digest("hex"), manifest.sha256);
const module = await WebAssembly.compile(bytes);
const decoder = new TextDecoder("utf-8", { fatal: true });
const values = [];
const buttons = new Map();
const instance = await WebAssembly.instantiate(module, {
  daylight_v1: {
    ui_number(value) { values.push(value); },
    ui_button(id, offset, length) {
      const memory = instance.exports.memory.buffer;
      assert.ok(length >= 0 && length <= 48 && offset >= 0 && offset <= memory.byteLength - length);
      buttons.set(id, decoder.decode(new Uint8Array(memory, offset, length)));
    },
  },
});
instance.exports.dl_start();
assert.equal(buttons.get(1), "Count");
instance.exports.dl_event(1, 1);
instance.exports.dl_event(1, 99);
instance.exports.dl_event(1, 1);
instance.exports.dl_stop();
assert.deepEqual(values, [0, 1, 2]);
assert.equal(instance.exports.memory.buffer.byteLength, manifest.max_pages * 65536);
assert.throws(() => instance.exports.memory.grow(1), RangeError);
console.log(`Pocket Counter passed. ${bytes.length}-byte module, two taps, memory cap enforced.`);
