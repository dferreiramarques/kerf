// Kerf: corre a cadeia de pedais do monco-fx fora da thread principal.
// Mensagem recebida:
//   { type: 'process', id, sampleRate, steps: [[pedalId, [[índice, valor], ...]], ...], samples: Float32Array }
//   -> responde { type: 'done', id, samples } (transferido, não copiado). Com um pedal com cauda
//      (o reverb) a resposta é mais comprida que o pedido: a cauda vem depois da slice.
// Uma instância por id de pedal (a cadeia do Kerf não repete pedais), reposta a zero em cada trabalho.
importScripts('monco-fx.js');

let mod = null;
const pedals = new Map(); // id -> { handle, sampleRate }
let buf = 0, cap = 0;
const ready = MoncoFX().then((m) => { mod = m; postMessage({ type: 'ready' }); })
    .catch((err) => postMessage({ type: 'error', message: String(err) }));

function pedalFor(id, sampleRate) {
    let p = pedals.get(id);
    if (!p) {
        const len = mod.lengthBytesUTF8(id) + 1, s = mod._malloc(len);
        mod.stringToUTF8(id, s, len);
        const handle = mod._mfx_create(s, sampleRate);
        mod._free(s);
        if (!handle) return 0;
        p = { handle, sampleRate };
        pedals.set(id, p);
    } else if (p.sampleRate !== sampleRate) {
        mod._mfx_set_sample_rate(p.handle, sampleRate);
        p.sampleRate = sampleRate;
    }
    return p.handle;
}

onmessage = async (e) => {
    const msg = e.data;
    if (msg.type !== 'process') return;
    await ready;
    let out = msg.samples;
    const n = out.length;
    if (mod && n) {
        // parâmetros primeiro: a cauda de cada pedal depende deles
        const chain = [];
        let total = n;
        for (const [id, values] of msg.steps) {
            const h = pedalFor(id, msg.sampleRate);
            if (!h) continue;
            for (const [i, v] of values) mod._mfx_set_param(h, i, v);
            const tail = mod._mfx_tail_samples(h);
            total += tail;
            chain.push([h, tail]);
        }
        if (total > cap) { if (buf) mod._free(buf); buf = mod._malloc(total * 4); cap = total; }
        const base = buf >> 2;   // HEAPF32 relido a cada uso: muda quando a memória cresce
        mod.HEAPF32.set(out, base);
        mod.HEAPF32.fill(0, base + n, base + total);
        let len = n;
        for (const [h, tail] of chain) {
            mod._mfx_reset(h);
            len += tail;   // a cauda passa pelos pedais seguintes
            mod._mfx_process(h, buf, len);
        }
        out = mod.HEAPF32.slice(base, base + len);
    }
    postMessage({ type: 'done', id: msg.id, samples: out }, [out.buffer]);
};
