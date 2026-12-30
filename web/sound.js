// The sound side of the page. It runs in an AudioWorklet, or in the page itself where the browser
// has none. All the sound comes from drip.wasm; this only passes bytes and messages.
// What a message is about. Each is four numbers: one of these, and three that go with it.
const T_PARAM = 1, T_NOTE = 2, T_MIDI = 3, T_DEEP = 4, T_BEND = 5;

class DripSound {
  constructor(bytes, rate) {
    const w = new WebAssembly.Instance(new WebAssembly.Module(bytes), {}).exports;
    w.__wasm_call_ctors?.();
    this.w = w;
    this.size = w.drip_telemetry_size();
    const block = n => {
      const at = w.blood_alloc(n, 16) >>> 0;
      new Uint8Array(w.memory.buffer, at, n).fill(0);
      return at;
    };
    this.engine = block(w.drip_engine_size());
    this.left = block(4096 * 4);
    this.right = block(4096 * 4);
    this.tele = block(this.size * 4);
    w.drip_engine_init(this.engine, rate);
  }
  take(all) {
    const { w, engine } = this;
    for (let i = 0; i < all.length; i += 4) {
      const kind = all[i], a = all[i + 1], b = all[i + 2], c = all[i + 3];
      if (kind === T_PARAM) w.drip_param(engine, a, b);
      if (kind === T_NOTE) w.drip_note(engine, a, b);
      if (kind === T_MIDI) w.drip_midi_apply(engine, a, b, c);
      if (kind === T_DEEP) w.drip_deep(engine, a, b);
      if (kind === T_BEND) w.drip_bend(engine, a);
    }
  }
  render(left, right) {
    const { w } = this, n = left.length;
    w.drip_render(this.engine, this.left, n, this.right, n);
    left.set(new Float32Array(w.memory.buffer, this.left, n));
    right.set(new Float32Array(w.memory.buffer, this.right, n));
  }
  telemetry() {
    this.w.drip_telemetry(this.engine, this.tele, this.size);
    return new Float32Array(this.w.memory.buffer, this.tele, this.size).slice();
  }
}

if (typeof registerProcessor === 'function') {
  registerProcessor('drip', class extends AudioWorkletProcessor {
    constructor(options) {
      super();
      this.sound = new DripSound(options.processorOptions.bytes, sampleRate);
      this.port.onmessage = e => this.sound.take(e.data);
      this.blocks = 0;
    }
    process(_, [out]) {
      this.sound.render(out[0], out[1] ?? out[0]);
      if (++this.blocks % 6 === 0) this.port.postMessage(this.sound.telemetry());
      return true;
    }
  });
}
