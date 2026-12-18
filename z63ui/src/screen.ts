// The 36-byte header live.go puts before a picture.
function frameHeader(buf: ArrayBuffer) {
  const dv = new DataView(buf);
  const nl = dv.getUint32(32, true);
  return {
    pixels: (dv.getUint32(4, true) & 1) !== 0,
    seq: dv.getBigUint64(8, true),
    w: dv.getUint32(16, true),
    h: dv.getUint32(20, true),
    count: Number(dv.getBigUint64(24, true)),
    note: new TextDecoder().decode(new Uint8Array(buf, 36, nl)),
    at: 36 + nl,
  };
}


export async function monitor(canvas: HTMLCanvasElement, ready: () => void) {
  const ctx = canvas.getContext("2d")!;
  let seq = 0n;
  for (;;) {
    try {
      const r = await fetch(`frame://localhost/next?after=${seq}`, {cache: "no-store"});
      const buf = await r.arrayBuffer();
      const f = frameHeader(buf);
      seq = f.seq;
      if (!f.pixels) continue;
      if (canvas.width !== f.w || canvas.height !== f.h) {
        canvas.width = f.w;
        canvas.height = f.h;
      }
      canvas.style.width = `min(100cqw, ${100*f.w/f.h}cqh)`;
      ctx.putImageData(new ImageData(new Uint8ClampedArray(buf, f.at, f.w*f.h*4), f.w, f.h),0,0);
      ready();
    } catch {
      await new Promise(resolve => setTimeout(resolve, 500));
    }
  }
}
