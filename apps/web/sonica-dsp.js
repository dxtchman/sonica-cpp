// Sonica's sound chain for a web page: puts the engine's C++ sound chain (sonica-dsp.wasm, run by
// sonica-worklet.js on the browser's audio thread) into a Web Audio graph.
//
//   import { createSonicaNode } from './sonica-dsp.js';
//   const ctx = new AudioContext();
//   const sonica = await createSonicaNode(ctx);              // files next to this one, or pass wasmUrl/workletUrl
//   ctx.createMediaElementSource(audio).connect(sonica.node).connect(ctx.destination);
//   await sonica.setPreset('Rock');                          // 10 bands; setPreset('Rock', 31) for 31
//   await sonica.setSettings({ eqOn: true, width: 1.4 });    // resolves with the new state once it's playing
//   sonica.presets                                           // [{ index, name, group }]
//
// Every change returns a promise (rejected if the audio thread refuses it, e.g. a misspelt setting); awaiting it
// is optional.
//
// Settings use the names of the C struct sonica_sound_settings in camelCase: eqOn, bandCount, bands, freqs, qs,
// bass, treble, preamp, autoHeadroom, replayGainDb, mono, balance, width, crossfeed, vocals, bitPerfect.

const loaded = new WeakMap(); // AudioContext -> Promise of addModule (a module is added once per context)

/**
 * Makes the node. Resolves once the wasm is running on the audio thread.
 *   wasmUrl, workletUrl  where sonica-dsp.wasm and sonica-worklet.js are (default: next to this file)
 *   channels             the chain's channel count: 2 (default) folds mono and surround to stereo first with Web
 *                        Audio's standard mix, like the Sonica decoder does on the other platforms
 */
export async function createSonicaNode(context, options = {}) {
  const wasmUrl = options.wasmUrl || new URL('./sonica-dsp.wasm', import.meta.url);
  const workletUrl = options.workletUrl || new URL('./sonica-worklet.js', import.meta.url);
  const channels = options.channels || 2;

  let adding = loaded.get(context);
  if (!adding) {
    adding = context.audioWorklet.addModule(workletUrl);
    loaded.set(context, adding);
    adding.catch(() => loaded.delete(context));
  }
  const [wasmBytes] = await Promise.all([
    fetch(wasmUrl).then((r) => {
      if (!r.ok) throw new Error(`sonica-dsp.wasm: HTTP ${r.status} for ${r.url}`);
      return r.arrayBuffer();
    }),
    adding,
  ]);

  // The wasm goes in as bytes (an AudioWorkletGlobalScope can't fetch); the worklet compiles it itself.
  const node = new AudioWorkletNode(context, 'sonica-chain', {
    numberOfInputs: 1,
    numberOfOutputs: 1,
    outputChannelCount: [channels],
    channelCount: channels,
    channelCountMode: 'explicit',
    channelInterpretation: 'speakers',
    processorOptions: { wasmBytes },
  });
  const sonica = new SonicaNode(node);
  await sonica.ready;
  return sonica;
}

export class SonicaNode {
  constructor(node) {
    /** The AudioWorkletNode: connect sound into it and out of it. */
    this.node = node;
    /** Built-in EQ presets: [{ index, name, group }]. */
    this.presets = [];
    /** The struct's layout as the wasm reported it: [{ name, key, offset, kind, length }]. */
    this.layout = [];
    /** The latest settings the audio thread is using (plus guardDb, transparent, sampleRate). */
    this.state = null;
    this.version = '';
    /** Called with the new state after every change. */
    this.onstate = null;
    /** Called with a message when the audio thread reports a problem nobody is waiting for (default: console.warn). */
    this.onerror = (message) => console.warn(message);

    this.nextId = 1;
    this.waiting = new Map(); // id -> { resolve, reject }
    this.ready = new Promise((resolve, reject) => {
      node.port.onmessage = (e) => {
        const m = e.data || {};
        const w = m.id !== undefined ? this.waiting.get(m.id) : undefined;
        if (w) this.waiting.delete(m.id);
        if (m.type === 'ready') {
          this.version = m.version;
          this.presets = m.presets;
          this.layout = m.layout;
          this.state = m.state;
          resolve(this);
        } else if (m.type === 'state') {
          this.state = m.state;
          if (this.onstate) this.onstate(m.state);
          if (w) w.resolve(m.state);
        } else if (m.type === 'ack') {
          if (w) w.resolve(this.state);
        } else if (m.type === 'error') {
          if (w) w.reject(new Error(m.message));
          else if (!this.state) reject(new Error(m.message));
          else if (this.onerror) this.onerror(m.message);
        }
      };
    });
    node.addEventListener('processorerror', () => {
      if (this.onerror) this.onerror('sonica-chain: the audio thread stopped with an error');
    });
  }

  /** Posts a message; the promise resolves (with the state) once the audio thread has applied it. */
  send(message) {
    const id = this.nextId++;
    const done = new Promise((resolve, reject) => this.waiting.set(id, { resolve, reject }));
    this.node.port.postMessage({ ...message, id });
    return done;
  }

  /** Changes only the given settings, e.g. { eqOn: true, width: 1.4, bands: [...] }. */
  setSettings(settings) {
    return this.send({ type: 'settings', settings });
  }

  /** Loads a built-in preset (by name or index) stretched to 10, 15 or 31 bands. Doesn't switch the EQ on. */
  setPreset(nameOrIndex, bands = 10) {
    return this.send(typeof nameOrIndex === 'number'
      ? { type: 'preset', index: nameOrIndex, bands }
      : { type: 'preset', name: nameOrIndex, bands });
  }

  /** Automix transition effects: bass cut 0..1, high-pass Hz (0 off), echo send 0..1, echo time ms, dry 0..1. */
  setFx({ lowCut = 0, highpassHz = 0, echoSend = 0, echoMs = 250, dry = 1 } = {}) {
    return this.send({ type: 'fx', lowCut, highpassHz, echoSend, echoMs, dry });
  }

  /** Forgets the filters' memory (after a seek, or a song that doesn't follow on). */
  flush() {
    return this.send({ type: 'flush' });
  }

  /** Disconnects the node and frees the chain on the audio thread. */
  dispose() {
    this.node.disconnect();
    return this.send({ type: 'dispose' });
  }
}
