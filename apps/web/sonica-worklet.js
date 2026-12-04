// Sonica's sound chain on the browser's audio thread: an AudioWorkletProcessor running the engine's own C++ sound
// chain (engine/src/dsp, through the C API in engine/include/sonica/sonica.h) compiled to WebAssembly
// (sonica-dsp.wasm). The same code, in the same order and precision, as on the PC, Android and the iPhone, so the
// web sounds bit-identical to them (apps/web/test/worklet_golden_test.mjs checks it against the Kotlin original).
//
// Loaded with audioContext.audioWorklet.addModule('sonica-worklet.js'); sonica-dsp.js does all of this for you.
// An AudioWorkletGlobalScope has no fetch() and no TextDecoder, so the page hands the wasm in:
//
//   new AudioWorkletNode(ctx, 'sonica-chain', { processorOptions: { wasmBytes } })   // an ArrayBuffer, or
//   new AudioWorkletNode(ctx, 'sonica-chain', { processorOptions: { wasmModule } })  // a WebAssembly.Module
//
// Messages to node.port (each may carry an id, which the answer repeats):
//   { type: 'settings', settings: { eqOn: true, width: 1.4, bands: [...], ... } }          -> 'state'
//        any field of sonica_sound_settings, by its camelCase name (eq_on -> eqOn, replay_gain_db ->
//        replayGainDb); only the fields given change. Booleans are fine for the int switches. Unknown names are
//        refused with an 'error', so a typo never goes unnoticed.
//   { type: 'preset', name: 'Rock', bands: 10 }   a built-in preset (or index: n) stretched to 10, 15 or 31 bands;
//        the EQ switch is left as it is                                                        -> 'state'
//   { type: 'getState' }                                                                       -> 'state'
//   { type: 'fx', lowCut, highpassHz, echoSend, echoMs, dry }   Automix transition effects     -> 'ack'
//   { type: 'flush' }        forget the filters' memory (after a seek)                         -> 'ack'
//   { type: 'dispose' }      free the chain; the node then passes sound through untouched      -> 'ack'
// Messages from node.port:
//   { type: 'ready', version, presets: [{ index, name, group }], layout: [{ name, key, offset, kind, length }],
//     state }
//   { type: 'state', id, state: { eqOn, bandCount, bands, ..., guardDb, transparent, sampleRate } }
//   { type: 'ack', id }
//   { type: 'error', id, message }
//
// The JavaScript never hard-codes where a field lives in the C struct: it reads the layout from the wasm at start
// (apps/web/src/settings_layout.c, filled in by the compiler), so the two cannot drift apart. Nothing is allocated
// per audio block.
'use strict';

const SONICA_MAX_FRAMES = 128; // Web Audio's block; a bigger one (renderSizeHint) grows the buffers once
const SONICA_MAX_CHANNELS = 8; // what the chain handles

/** "replay_gain_db" -> "replayGainDb" */
function sonicaCamel(name) {
  return name.replace(/_([a-z])/g, (_, c) => c.toUpperCase());
}

/** A C string out of wasm memory (UTF-8; worklets have no TextDecoder). */
function sonicaCString(bytes, ptr) {
  let s = '';
  for (let i = ptr; i < bytes.length && bytes[i] !== 0;) {
    let c = bytes[i++];
    if (c >= 0xf0) c = ((c & 7) << 18) | ((bytes[i++] & 63) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
    else if (c >= 0xe0) c = ((c & 15) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
    else if (c >= 0xc0) c = ((c & 31) << 6) | (bytes[i++] & 63);
    s += String.fromCodePoint(c);
  }
  return s;
}

/** What the module may ask of its host. A standalone sonica-dsp.wasm needs (almost) nothing. */
function sonicaImports(module) {
  const imports = {};
  for (const imp of WebAssembly.Module.imports(module)) {
    if (imp.kind !== 'function') continue;
    const ns = (imports[imp.module] = imports[imp.module] || {});
    if (imp.name === 'emscripten_notify_memory_growth') {
      ns[imp.name] = () => {}; // the views are re-made whenever memory.buffer changes
    } else if (imp.name === 'proc_exit' || imp.name === 'abort') {
      ns[imp.name] = (code) => { throw new Error('sonica-dsp stopped (' + imp.name + ' ' + code + ')'); };
    } else {
      ns[imp.name] = () => 52; // WASI "not supported" for anything else (fd_write: nothing to print to)
    }
  }
  return imports;
}

class SonicaChainProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const o = (options && options.processorOptions) || {};
    this.wasm = null;          // the instance's exports, once ready
    this.chain = 0;
    this.pending = [];         // messages that came before the wasm was ready
    this.port.onmessage = (e) => this.onMessage(e.data);
    const source = o.wasmModule || o.wasmBytes;
    if (!source) {
      this.pending = null;
      this.fail('no wasm: pass processorOptions.wasmBytes or wasmModule');
      return;
    }
    this.start(source).catch((err) => {
      const message = 'could not start: ' + (err && err.message ? err.message : err);
      const queued = this.pending || [];
      this.pending = null;
      this.wasm = null;
      this.fail(message);
      for (const m of queued) this.fail(message, m && m.id);
    });
  }

  async start(source) {
    const module = source instanceof WebAssembly.Module ? source : await WebAssembly.compile(source);
    const instance = await WebAssembly.instantiate(module, sonicaImports(module));
    const w = instance.exports;
    if (w._initialize) w._initialize(); // the C++ constructors (a reactor module has no main)
    this.wasm = w;
    this.memory = w.memory;
    this.refreshViews();
    this.readLayout();

    this.settings = w.malloc(w.sonica_web_settings_size());
    w.sonica_settings_default(this.settings);
    this.chain = w.sonica_chain_new();
    if (!this.settings || !this.chain) throw new Error('out of memory');
    // The Automix echo's memory, now: settings and effects arrive on this same audio thread later, where making
    // 1.5 MB in the middle of playing could cause a dropout.
    w.sonica_chain_prepare_fx(this.chain);
    this.frames = 0;
    this.channels = 0;
    this.inPtr = 0;
    this.outPtr = 0;
    this.ensureBuffers(SONICA_MAX_FRAMES, 2);
    this.configure();

    const presets = [];
    for (let i = 0, n = w.sonica_preset_count(); i < n; i++) {
      presets.push({ index: i, name: this.cString(w.sonica_preset_name(i)), group: this.cString(w.sonica_preset_group(i)) });
    }
    this.presets = presets;
    this.port.postMessage({
      type: 'ready',
      version: this.cString(w.sonica_version()),
      presets,
      layout: this.layout.map((f) => ({ name: f.name, key: f.key, offset: f.offset, kind: f.kind, length: f.length })),
      state: this.state(),
    });
    const queued = this.pending;
    this.pending = null;
    for (const m of queued) this.onMessage(m);
  }

  fail(message, id) {
    this.port.postMessage({ type: 'error', id, message: 'sonica-chain: ' + message });
  }

  refreshViews() {
    if (this.heapBuffer === this.memory.buffer) return;
    this.heapBuffer = this.memory.buffer;
    this.u8 = new Uint8Array(this.heapBuffer);
    this.i32 = new Int32Array(this.heapBuffer);
    this.f32 = new Float32Array(this.heapBuffer);
  }

  cString(ptr) {
    this.refreshViews();
    return sonicaCString(this.u8, ptr);
  }

  /** The struct's fields, straight from the compiler (src/settings_layout.c). */
  readLayout() {
    const w = this.wasm;
    const size = w.sonica_web_settings_size();
    this.layout = [];
    this.fields = new Map();
    for (let i = 0, n = w.sonica_web_field_count(); i < n; i++) {
      const name = this.cString(w.sonica_web_field_name(i));
      const f = {
        name,
        key: sonicaCamel(name),
        offset: w.sonica_web_field_offset(i),
        kind: String.fromCharCode(w.sonica_web_field_kind(i)),
        length: w.sonica_web_field_length(i),
      };
      if ((f.kind !== 'i' && f.kind !== 'f') || f.offset < 0 || f.offset % 4 || f.length < 1 || f.offset + 4 * f.length > size) {
        throw new Error('bad layout for ' + name);
      }
      this.layout.push(f);
      this.fields.set(f.key, f);
    }
  }

  /** Room for frames x channels of interleaved floats in and out (only when a block is bigger than before). */
  ensureBuffers(frames, channels) {
    if (frames <= this.frames && channels <= this.channels) return;
    const w = this.wasm;
    this.frames = Math.max(frames, this.frames);
    this.channels = Math.max(channels, this.channels, 2);
    if (this.inPtr) w.free(this.inPtr);
    if (this.outPtr) w.free(this.outPtr);
    const bytes = this.frames * this.channels * 4;
    this.inPtr = w.malloc(bytes);
    this.outPtr = w.malloc(bytes);
    if (!this.inPtr || !this.outPtr) throw new Error('out of memory');
    this.refreshViews();
  }

  configure() {
    this.wasm.sonica_chain_configure(this.chain, this.settings, sampleRate);
    this.refreshViews();
  }

  /** Writes the given fields into the C struct. Unknown names are refused, so a typo never goes unnoticed. */
  writeSettings(values) {
    const unknown = Object.keys(values).filter((k) => !this.fields.has(k));
    if (unknown.length) throw new Error('unknown setting ' + unknown.join(', '));
    for (const [key, value] of Object.entries(values)) {
      const isList = Array.isArray(value) || ArrayBuffer.isView(value);
      if (isList !== this.fields.get(key).length > 1) throw new Error(key + (isList ? ' is a single value' : ' must be a list'));
    }
    this.refreshViews();
    for (const [key, value] of Object.entries(values)) {
      const f = this.fields.get(key);
      const view = f.kind === 'i' ? this.i32 : this.f32;
      const at = (this.settings + f.offset) >> 2;
      const list = f.length > 1 ? value : [value];
      const n = Math.min(list.length, f.length);
      for (let i = 0; i < n; i++) {
        const v = list[i];
        if (f.kind === 'i') view[at + i] = typeof v === 'boolean' ? (v ? 1 : 0) : Math.trunc(Number(v)) | 0;
        else view[at + i] = Number(v); // rounded to float32 by the array, exactly as C would store it
      }
    }
  }

  /** The struct as a plain object (camelCase names), plus what the chain made of it. */
  state() {
    this.refreshViews();
    const s = {};
    for (const f of this.layout) {
      const view = f.kind === 'i' ? this.i32 : this.f32;
      const at = (this.settings + f.offset) >> 2;
      s[f.key] = f.length > 1 ? Array.from(view.subarray(at, at + f.length)) : view[at];
    }
    const count = s.bandCount;
    if (typeof count === 'number') {
      for (const k of ['bands', 'freqs', 'qs']) if (Array.isArray(s[k])) s[k] = s[k].slice(0, Math.max(0, count));
    }
    s.guardDb = this.wasm.sonica_guard_db(this.settings, sampleRate);
    s.transparent = this.wasm.sonica_chain_is_transparent(this.chain, 2) !== 0;
    s.sampleRate = sampleRate;
    return s;
  }

  onMessage(m) {
    if (!m || typeof m !== 'object') return;
    if (this.pending) {
      this.pending.push(m);
      return;
    }
    if (!this.wasm || !this.chain) {
      this.fail('not running', m.id);
      return;
    }
    try {
      const w = this.wasm;
      switch (m.type) {
        case 'settings':
          this.writeSettings(m.settings || {});
          this.configure();
          break;
        case 'preset': {
          let index = typeof m.index === 'number' ? m.index : -1;
          if (index < 0) {
            const want = String(m.name || '').toLowerCase();
            const p = this.presets.find((x) => x.name.toLowerCase() === want);
            index = p ? p.index : -1;
          }
          if (w.sonica_settings_preset(this.settings, index, m.bands || 10) !== 0) {
            throw new Error('no preset ' + (m.name !== undefined ? m.name : index) + ' for ' + (m.bands || 10) + ' bands');
          }
          this.configure();
          break;
        }
        case 'fx':
          // Sent often during an Automix blend: answered with a bare 'ack', not the whole state.
          w.sonica_chain_set_fx(this.chain, num(m.lowCut, 0), num(m.highpassHz, 0), num(m.echoSend, 0), num(m.echoMs, 250), num(m.dry, 1));
          this.port.postMessage({ type: 'ack', id: m.id });
          return;
        case 'flush':
          w.sonica_chain_flush(this.chain);
          this.port.postMessage({ type: 'ack', id: m.id });
          return;
        case 'getState':
          break;
        case 'dispose':
          w.sonica_chain_free(this.chain);
          w.free(this.settings);
          this.chain = 0;
          this.settings = 0;
          this.port.postMessage({ type: 'ack', id: m.id });
          return;
        default:
          throw new Error('unknown message ' + m.type);
      }
      this.port.postMessage({ type: 'state', id: m.id, state: this.state() });
    } catch (err) {
      this.fail(err && err.message ? err.message : String(err), m.id);
    }
  }

  process(inputs, outputs) {
    const input = inputs[0];
    const output = outputs[0];
    if (!output || output.length === 0) return true;
    const frames = output[0].length;
    const inCh = input ? Math.min(input.length, SONICA_MAX_CHANNELS) : 0;
    if (inCh === 0) {
      for (let c = 0; c < output.length; c++) output[c].fill(0);
      return true;
    }
    const w = this.wasm;
    if (!w || !this.chain || w.sonica_chain_is_transparent(this.chain, inCh)) {
      // Not started yet, or nothing to do: the samples go through untouched (bit-perfect).
      for (let c = 0; c < output.length; c++) {
        if (c < inCh) output[c].set(input[c]);
        else output[c].fill(0);
      }
      return true;
    }
    if (frames > this.frames || inCh > this.channels) this.ensureBuffers(frames, inCh);
    if (this.heapBuffer !== this.memory.buffer) this.refreshViews();

    // Web Audio's planar channels -> the chain's interleaved frames.
    let heap = this.f32;
    const inBase = this.inPtr >> 2;
    for (let c = 0; c < inCh; c++) {
      const src = input[c];
      for (let f = 0, i = inBase + c; f < frames; f++, i += inCh) heap[i] = src[f];
    }
    const outCh = w.sonica_chain_process(this.chain, this.inPtr, inCh, frames, this.outPtr);
    if (this.heapBuffer !== this.memory.buffer) {
      this.refreshViews(); // the chain grew its memory (its first echo)
      heap = this.f32;
    }
    // ... and back.
    const outBase = this.outPtr >> 2;
    for (let c = 0; c < output.length; c++) {
      const dst = output[c];
      if (c >= outCh) {
        dst.fill(0);
        continue;
      }
      for (let f = 0, i = outBase + c; f < frames; f++, i += outCh) dst[f] = heap[i];
    }
    return true;
  }
}

function num(v, d) {
  return typeof v === 'number' && isFinite(v) ? v : d;
}

registerProcessor('sonica-chain', SonicaChainProcessor);
