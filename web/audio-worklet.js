// Plays the interleaved s16 stereo ring buffer filled by web_platform.cpp.
class CzxAudio extends AudioWorkletProcessor {
  constructor({ processorOptions: o }) {
    super();
    this.frames = o.frames;
    this.pcm = new Int16Array(o.memory, o.ring, o.frames * 2);
    this.rpos = new Uint32Array(o.memory, o.readPos, 1);
    this.wpos = new Uint32Array(o.memory, o.writePos, 1);
    this.buffering = true;
    this.stopped = false;
    this.port.onmessage = () => { this.stopped = true; };
  }

  process(_inputs, [[left, right]]) {
    if (this.stopped) return false;
    let r = Atomics.load(this.rpos, 0);
    const avail = (Atomics.load(this.wpos, 0) - r) >>> 0;
    // After an underrun wait for half a buffer; one longer gap beats continuous crackle.
    if (this.buffering && avail < this.frames / 2) return true;
    this.buffering = avail < left.length;
    const n = Math.min(avail, left.length);
    for (let i = 0; i < n; ++i) {
      const idx = (r % this.frames) * 2;
      left[i] = this.pcm[idx] / 32768;
      if (right) right[i] = this.pcm[idx + 1] / 32768;
      r = (r + 1) >>> 0;
    }
    Atomics.store(this.rpos, 0, r);
    return true;
  }
}
registerProcessor('czx-audio', CzxAudio);
