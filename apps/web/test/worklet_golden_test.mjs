// Proves the web build sounds identical: runs the real AudioWorklet (sonica-worklet.js, unchanged) with the real
// sonica-dsp.wasm under Node, feeding it Web Audio style 128-frame planar blocks, and compares what comes out with
// what the original Kotlin sound chain made from the same signals and settings (tests/golden, chain_*.f32).
//
//   node worklet_golden_test.mjs <sonica-dsp.wasm> <tests/golden> [sonica-worklet.js]
//
// Only the AudioWorkletGlobalScope around the processor is stood in for (AudioWorkletProcessor, its port,
// registerProcessor, sampleRate). The settings go in as the same port messages a page sends, so the struct packing
// tested here is the one the browser runs. Every sample must match the Kotlin's to the bit (see TOLERANCE).
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
// --allow-rounding: accept last-bit differences (the C++ test's tolerance) instead of demanding every bit.
const allowRounding = args.includes('--allow-rounding');
const [wasmPath, goldenDir, workletArg] = args.filter((a) => !a.startsWith('--'));
if (!wasmPath || !goldenDir) {
  console.log('usage: node worklet_golden_test.mjs <sonica-dsp.wasm> <golden dir> [sonica-worklet.js] [--allow-rounding]');
  process.exit(2);
}
const workletPath = workletArg || path.join(here, '..', 'sonica-worklet.js');

const FRAMES = 16384;     // the golden signals' length
const GOLDEN_BLOCK = 512; // the block size the Kotlin generator used (Automix effects change per block)
const QUANTUM = 128;      // Web Audio's block
// WebAssembly maths is exactly specified and the maths library (musl) is compiled into sonica-dsp.wasm, so the web
// build gives the same bits in every browser, and they must be the Kotlin's bits exactly. With --allow-rounding,
// the C++ golden test's tolerance instead: one step of a 24-bit sample.
const TOLERANCE = allowRounding ? 1.2e-7 : 0;

let failures = 0;
let checks = 0;
const fail = (what) => { failures++; console.log('FAIL  ' + what); };

// ---------------------------------------------------------------- a minimal AudioWorkletGlobalScope

class FakePort {
  constructor() { this.onmessage = null; this.inbox = []; this.waiters = []; this.expectErrors = false; }
  postMessage(m) { // processor -> page
    this.inbox.push(m);
    if (m && m.type === 'error' && !this.expectErrors) fail('worklet: ' + m.message);
    for (const w of this.waiters.splice(0)) w();
  }
  send(m) { this.onmessage({ data: m }); } // page -> processor, delivered at once (between blocks)
  async next(type) {
    for (;;) {
      const i = this.inbox.findIndex((m) => m.type === type || m.type === 'error');
      if (i >= 0) return this.inbox.splice(i, 1)[0];
      await new Promise((r) => this.waiters.push(r));
    }
  }
  last(type) {
    for (let i = this.inbox.length - 1; i >= 0; i--) if (this.inbox[i].type === type) return this.inbox[i];
    return null;
  }
}
globalThis.AudioWorkletProcessor = class { constructor() { this.port = new FakePort(); } };
let Processor = null;
globalThis.registerProcessor = (name, cls) => {
  if (name !== 'sonica-chain') fail('registered ' + name);
  Processor = cls;
};
globalThis.sampleRate = 44100;
vm.runInThisContext(fs.readFileSync(workletPath, 'utf8'), { filename: workletPath });
if (!Processor) {
  console.log('FAIL  sonica-worklet.js registered no processor');
  process.exit(1);
}

// ---------------------------------------------------------------- golden files

const readF32 = (name) => {
  const b = fs.readFileSync(path.join(goldenDir, name));
  return new Float32Array(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength));
};

/** The case list, parsed by the same rules as GoldenGen.kt and dsp_golden_test.cpp. */
function parseCases() {
  const out = [];
  for (const line of fs.readFileSync(path.join(goldenDir, 'chain_scenarios.txt'), 'utf8').split('\n')) {
    const t = line.trim();
    if (!t || t.startsWith('#')) continue;
    const kv = {};
    for (const w of t.split(/\s+/)) {
      const eq = w.indexOf('=');
      if (eq > 0) kv[w.slice(0, eq)] = w.slice(eq + 1);
    }
    out.push(kv);
  }
  return out;
}

/** guardDb.<case> from eqmath.txt (what Prevent clipping turns down by, as the Kotlin computed it). */
function guardFacts() {
  const facts = new Map();
  for (const line of fs.readFileSync(path.join(goldenDir, 'eqmath.txt'), 'utf8').split('\n')) {
    const [key, type, rest] = line.split('\t');
    if (key && key.startsWith('guardDb.') && type !== 'S') facts.set(key.slice(8), Number(rest));
  }
  return facts;
}

const num = (kv, k, d) => (kv[k] === undefined ? d : Math.fround(parseFloat(kv[k])));
const on = (kv, k) => kv[k] === 'on';

/** The case's settings, as the page would send them (same defaults as the C++ test's Case::settings()). */
function settingsFor(kv) {
  return {
    eqOn: on(kv, 'eq'),
    bass: num(kv, 'bass', 0),
    treble: num(kv, 'treble', 0),
    preamp: num(kv, 'preamp', 0),
    autoHeadroom: (kv.guard || 'on') === 'on',
    replayGainDb: num(kv, 'rg', 0),
    mono: on(kv, 'mono'),
    balance: num(kv, 'balance', 0),
    width: num(kv, 'width', 1),
    crossfeed: on(kv, 'crossfeed'),
    vocals: num(kv, 'vocals', 1),
    bitPerfect: on(kv, 'bitperfect'),
  };
}

/** The Automix effects for 512-frame block b, exactly as applyFx() in the C++ test and GoldenGen.kt. */
function fxFor(fx, b, blocks) {
  const t = Math.fround(b / (blocks - 1));
  if (fx === 'blend') {
    return {
      lowCut: t,
      highpassHz: b < 4 ? 0 : Math.fround(40 + Math.fround(2000 * t)),
      echoSend: b >= 8 && b < 20 ? 0.5 : 0,
      echoMs: 120,
      dry: Math.fround(1 - Math.fround(Math.fround(0.7) * t)), // 1.0f - 0.7f * t, all in float
    };
  }
  if (fx === 'echo') return { lowCut: 0, highpassHz: 0, echoSend: b < 10 ? 0.6 : 0, echoMs: 250, dry: b < 10 ? 1 : 0 };
  return null;
}

// ---------------------------------------------------------------- running a case through the worklet

async function newProcessor(rate, processorOptions) {
  globalThis.sampleRate = rate;
  const p = new Processor({ numberOfInputs: 1, numberOfOutputs: 1, processorOptions });
  const ready = await p.port.next('ready');
  return { p, ready };
}

async function runCase(kv, input, inCh, wasm) {
  const rate = parseFloat(kv.rate || '44100');
  const { p } = await newProcessor(rate, wasm);
  const presetName = (kv.preset || 'Flat').replace(/_/g, ' ');
  p.port.send({ type: 'preset', name: presetName, bands: parseInt(kv.bands || '10', 10) });
  p.port.send({ type: 'settings', settings: settingsFor(kv) });
  const state = p.port.last('state').state;

  const outCh = inCh === 4 ? 2 : inCh;
  const out = new Float32Array(FRAMES * outCh);
  const gain = num(kv, 'gain', 1);
  const fx = kv.fx || '';
  const flushAt = parseInt(kv.flushat || '-1', 10);
  const blocks = Math.ceil(FRAMES / GOLDEN_BLOCK);
  // Allocated once, like the browser's own block buffers.
  const inputs = [Array.from({ length: inCh }, () => new Float32Array(QUANTUM))];
  const outputs = [Array.from({ length: outCh }, () => new Float32Array(QUANTUM))];
  for (let f = 0; f < FRAMES; f += QUANTUM) {
    if (f % GOLDEN_BLOCK === 0) {
      const b = f / GOLDEN_BLOCK;
      if (b === flushAt) p.port.send({ type: 'flush' });
      const m = fxFor(fx, b, blocks);
      if (m) p.port.send({ type: 'fx', ...m });
    }
    for (let c = 0; c < inCh; c++) {
      const ch = inputs[0][c];
      for (let i = 0; i < QUANTUM; i++) ch[i] = Math.fround(input[(f + i) * inCh + c] * gain);
    }
    if (p.process(inputs, outputs, {}) !== true) fail(kv.name + ': process() did not keep the node alive');
    for (let c = 0; c < outCh; c++) {
      const ch = outputs[0][c];
      for (let i = 0; i < QUANTUM; i++) out[(f + i) * outCh + c] = ch[i];
    }
  }
  p.port.send({ type: 'dispose' });
  return { out, state };
}

let totalSamples = 0;
let totalSame = 0;

function compare(what, got, want) {
  checks++;
  if (got.length !== want.length) {
    fail(`${what}: ${got.length} samples, Kotlin made ${want.length}`);
    return;
  }
  const g = new Uint32Array(got.buffer, got.byteOffset, got.length);
  const w = new Uint32Array(want.buffer, want.byteOffset, want.length);
  let same = 0;
  let maxDiff = 0;
  for (let i = 0; i < got.length; i++) {
    if (g[i] === w[i]) { same++; continue; }
    const d = Math.abs(got[i] - want[i]);
    if (!(d <= maxDiff)) maxDiff = d; // NaN counts as the worst
  }
  totalSamples += got.length;
  totalSame += same;
  const pct = got.length ? (100 * same) / got.length : 100;
  const line = `${what.padEnd(34)} ${pct.toFixed(2).padStart(6)}% bit-identical, largest difference ${Number(maxDiff.toPrecision(3))}`;
  if (maxDiff > TOLERANCE || Number.isNaN(maxDiff) || (!allowRounding && same !== got.length)) fail(line);
  else console.log('ok    ' + line);
}

// ---------------------------------------------------------------- main

const wasmBytes = fs.readFileSync(wasmPath);
const wasmBuffer = wasmBytes.buffer.slice(wasmBytes.byteOffset, wasmBytes.byteOffset + wasmBytes.byteLength);
const wasmModule = await WebAssembly.compile(wasmBuffer);
console.log(`The AudioWorklet (${path.basename(workletPath)}) with ${path.basename(wasmPath)} (${wasmBytes.length} bytes) ` +
  `against the Kotlin original (${goldenDir})`);
const imports = WebAssembly.Module.imports(wasmModule).map((i) => `${i.module}.${i.name}`);
console.log(`      wasm imports: ${imports.length ? imports.join(', ') : 'none'}`);

// Start-up: both ways of handing the wasm in, the version, the presets and the struct layout from the compiler.
{
  checks++;
  const { ready } = await newProcessor(44100, { wasmBytes: wasmBuffer });
  const { ready: ready2 } = await newProcessor(48000, { wasmModule });
  const keys = ready.layout.map((f) => f.key).join(',');
  const want = 'eqOn,bandCount,bands,freqs,qs,bass,treble,preamp,autoHeadroom,replayGainDb,mono,balance,width,crossfeed,vocals,bitPerfect';
  if (keys !== want) fail('settings layout: ' + keys);
  else if (ready2.version !== ready.version || !ready.presets.length) fail('ready message');
  else if (ready.state.bandCount !== 10 || ready.state.eqOn !== 0 || ready.state.autoHeadroom !== 1 || ready.state.width !== 1) {
    fail('default settings: ' + JSON.stringify(ready.state));
  } else {
    console.log(`ok    started from bytes and from a compiled module: Sonica ${ready.version}, ${ready.presets.length} presets, ` +
      `${ready.layout.length} settings fields (` +
      ready.layout.map((f) => `${f.name}@${f.offset}${f.length > 1 ? '[' + f.length + ']' : ''}`).join(' ') + ')');
  }
}

// A typo in a setting is refused, not silently ignored.
{
  checks++;
  const { p } = await newProcessor(44100, { wasmModule });
  p.port.expectErrors = true; // the error is the point here
  p.port.send({ type: 'settings', id: 7, settings: { eqOnn: true } });
  p.port.send({ type: 'settings', id: 8, settings: { width: [1, 2] } });
  const errs = p.port.inbox.filter((m) => m.type === 'error');
  const state = (p.port.send({ type: 'getState', id: 9 }), p.port.last('state'));
  if (errs.length !== 2 || errs[0].id !== 7 || !/unknown setting eqOnn/.test(errs[0].message) || errs[1].id !== 8) {
    fail('bad settings were not refused: ' + JSON.stringify(errs));
  } else if (state.id !== 9 || state.state.width !== 1 || state.state.eqOn !== 0) {
    fail('a refused change still changed something: ' + JSON.stringify(state));
  } else {
    console.log('ok    bad settings are refused and change nothing: ' + errs.map((e) => e.message).join('; '));
  }
}

const inputs = {
  stereo: [2, readF32('in_stereo.f32')],
  stems: [4, readF32('in_stems.f32')],
  mono: [1, readF32('in_mono.f32')],
  six: [6, readF32('in_six.f32')],
};
const guards = guardFacts();
const skipped = [];
let ran = 0;
for (const kv of parseCases()) {
  if (kv.autoeq) {
    // Headphone correction isn't in the C API yet (sonica_sound_settings has no AutoEQ profile).
    skipped.push(kv.name);
    continue;
  }
  const [inCh, input] = inputs[kv.input || 'stereo'];
  const { out, state } = await runCase(kv, input, inCh, { wasmModule });
  compare('worklet chain ' + kv.name, out, readF32(`chain_${kv.name}.f32`));
  ran++;
  if (kv.name === 'flat' || kv.name === 'bitperfect') {
    checks++;
    const a = new Uint32Array(out.buffer);
    const b = new Uint32Array(input.buffer, input.byteOffset, input.length);
    if (a.length !== b.length || a.some((v, i) => v !== b[i])) fail(`worklet chain ${kv.name} changed the samples`);
  }
  if (guards.has(kv.name)) {
    checks++;
    const d = Math.abs(state.guardDb - guards.get(kv.name));
    if (!(d <= 1e-5)) fail(`guardDb.${kv.name}: ${state.guardDb}, Kotlin ${guards.get(kv.name)}`);
  }
}

const pct = totalSamples ? ((100 * totalSame) / totalSamples).toFixed(4) : '0';
console.log(`\n${ran} chain cases through the worklet: ${pct}% of ${totalSamples} samples bit-identical to the Kotlin` +
  (skipped.length ? `; not run (no AutoEQ in the C API yet): ${skipped.join(', ')}` : ''));
console.log(`${checks} checks, ${failures} failed`);
process.exit(failures === 0 && ran > 0 ? 0 : 1);
