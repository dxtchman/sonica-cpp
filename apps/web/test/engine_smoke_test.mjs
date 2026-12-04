// The full engine compiled to WebAssembly (sonica-engine.js/.wasm), under Node: it starts, says which FFmpeg it
// has, and decodes a WAV file from Emscripten's in-memory file system (the decoder's sample-exact checks are in
// tests/decoder_test.cpp, which is also built for wasm and run under Node).
//
//   node engine_smoke_test.mjs <sonica-engine.js> [expect-ffmpeg: 1|0]
import { pathToFileURL } from 'node:url';

const [enginePath, expectArg] = process.argv.slice(2);
if (!enginePath) {
  console.log('usage: node engine_smoke_test.mjs <sonica-engine.js> [1|0]');
  process.exit(2);
}
const expectFfmpeg = expectArg !== '0';
let failures = 0;
const check = (ok, what) => {
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
  if (!ok) failures++;
};

const { default: createSonicaEngine } = await import(pathToFileURL(enginePath).href);
const engine = await createSonicaEngine();
const info = engine.ccall('sonica_web_engine_info', 'string', [], []);
check(/^Sonica \d+\.\d+\.\d+/.test(info), 'engine info: ' + info);
check(expectFfmpeg ? /FFmpeg/.test(info) : /no FFmpeg/.test(info), expectFfmpeg ? 'built with FFmpeg' : 'built without FFmpeg');
check(engine.ccall('sonica_preset_count', 'number', [], []) > 0, 'the sound chain C API is there too');

// One second of 16-bit stereo at 44.1 kHz with a known peak.
const rate = 44100;
const frames = rate;
const pcm = new Int16Array(frames * 2);
let peak = 0;
for (let f = 0; f < frames; f++) {
  for (let c = 0; c < 2; c++) {
    const v = Math.round(16000 * Math.sin(f * (0.02 + 0.01 * c)));
    pcm[f * 2 + c] = v;
    peak = Math.max(peak, Math.abs(v));
  }
}
const wav = new Uint8Array(44 + pcm.byteLength);
const dv = new DataView(wav.buffer);
const str = (at, s) => { for (let i = 0; i < s.length; i++) wav[at + i] = s.charCodeAt(i); };
str(0, 'RIFF'); dv.setUint32(4, 36 + pcm.byteLength, true); str(8, 'WAVE');
str(12, 'fmt '); dv.setUint32(16, 16, true); dv.setUint16(20, 1, true); dv.setUint16(22, 2, true);
dv.setUint32(24, rate, true); dv.setUint32(28, rate * 4, true); dv.setUint16(32, 4, true); dv.setUint16(34, 16, true);
str(36, 'data'); dv.setUint32(40, pcm.byteLength, true);
wav.set(new Uint8Array(pcm.buffer), 44);
engine.FS.writeFile('/song.wav', wav);

const probe = JSON.parse(engine.ccall('sonica_web_probe', 'string', ['string'], ['/song.wav']));
if (expectFfmpeg) {
  check(probe.ok, 'decodes a WAV in the browser file system: ' + JSON.stringify(probe));
  check(probe.label === 'WAV 16-bit 44.1 kHz' && probe.rate === rate && probe.channels === 2, 'quality tag, rate and channels');
  check(probe.frames === frames && Math.abs(probe.durationMs - 1000) <= 1, `every frame (${probe.frames})`);
  check(Math.abs(probe.peak - peak / 32768) < 1e-6, `the right samples (peak ${probe.peak})`);
  const missing = JSON.parse(engine.ccall('sonica_web_probe', 'string', ['string'], ['/nothing.flac']));
  check(!missing.ok && typeof missing.error === 'string', 'a missing file is an error: ' + missing.error);
} else {
  check(!probe.ok, 'no decoding without FFmpeg');
}

console.log(`\n${failures} failed`);
process.exit(failures ? 1 : 0);
