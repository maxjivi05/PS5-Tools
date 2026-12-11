"use strict";

const QR = (() => {
  const VERSIONS = [
    null,
    { ec: 10, groups: [[1, 16]], align: [] },
    { ec: 16, groups: [[1, 28]], align: [6, 18] },
    { ec: 26, groups: [[1, 44]], align: [6, 22] },
    { ec: 18, groups: [[2, 32]], align: [6, 26] },
    { ec: 24, groups: [[2, 43]], align: [6, 30] },
    { ec: 16, groups: [[4, 27]], align: [6, 34] },
    { ec: 18, groups: [[4, 31]], align: [6, 22, 38] },
    { ec: 22, groups: [[2, 38], [2, 39]], align: [6, 24, 42] },
    { ec: 22, groups: [[3, 36], [2, 37]], align: [6, 26, 46] },
    { ec: 26, groups: [[4, 43], [1, 44]], align: [6, 28, 50] }
  ];

  function gfMul(x, y) {
    let z = 0;
    for (let i = 7; i >= 0; i--) {
      z = (z << 1) ^ ((z >>> 7) * 0x11d);
      z ^= ((y >>> i) & 1) * x;
    }
    return z & 0xff;
  }

  function rsDivisor(degree) {
    const result = new Array(degree).fill(0);
    result[degree - 1] = 1;
    let root = 1;
    for (let i = 0; i < degree; i++) {
      for (let j = 0; j < result.length; j++) {
        result[j] = gfMul(result[j], root);
        if (j + 1 < result.length) result[j] ^= result[j + 1];
      }
      root = gfMul(root, 0x02);
    }
    return result;
  }

  function rsRemainder(data, divisor) {
    const result = new Array(divisor.length).fill(0);
    for (const b of data) {
      const factor = b ^ result.shift();
      result.push(0);
      for (let i = 0; i < divisor.length; i++) result[i] ^= gfMul(divisor[i], factor);
    }
    return result;
  }

  function utf8(text) {
    return Array.from(new TextEncoder().encode(text));
  }

  function dataCapacity(v) {
    return VERSIONS[v].groups.reduce((s, g) => s + g[0] * g[1], 0);
  }

  function encodeData(bytes, v) {
    const bits = [];
    const put = (val, len) => {
      for (let i = len - 1; i >= 0; i--) bits.push((val >>> i) & 1);
    };
    put(4, 4);
    put(bytes.length, v < 10 ? 8 : 16);
    bytes.forEach(b => put(b, 8));
    const cap = dataCapacity(v) * 8;
    put(0, Math.min(4, cap - bits.length));
    while (bits.length % 8) bits.push(0);
    const out = [];
    for (let i = 0; i < bits.length; i += 8) {
      let b = 0;
      for (let j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
      out.push(b);
    }
    for (let pad = 0xec; out.length < dataCapacity(v); pad ^= 0xec ^ 0x11) out.push(pad);
    return out;
  }

  function interleave(data, v) {
    const info = VERSIONS[v];
    const div = rsDivisor(info.ec);
    const blocks = [];
    let off = 0;
    for (const [count, len] of info.groups) {
      for (let i = 0; i < count; i++) {
        const d = data.slice(off, off + len);
        off += len;
        blocks.push({ d, e: rsRemainder(d, div) });
      }
    }
    const out = [];
    const maxLen = Math.max(...blocks.map(b => b.d.length));
    for (let i = 0; i < maxLen; i++) blocks.forEach(b => i < b.d.length && out.push(b.d[i]));
    for (let i = 0; i < info.ec; i++) blocks.forEach(b => out.push(b.e[i]));
    return out;
  }

  function build(v, codewords, mask) {
    const size = v * 4 + 17;
    const m = Array.from({ length: size }, () => new Array(size).fill(false));
    const fn = Array.from({ length: size }, () => new Array(size).fill(false));
    const set = (x, y, dark) => {
      m[y][x] = dark;
      fn[y][x] = true;
    };
    for (let i = 0; i < size; i++) {
      set(6, i, i % 2 === 0);
      set(i, 6, i % 2 === 0);
    }
    const finder = (cx, cy) => {
      for (let dy = -4; dy <= 4; dy++) {
        for (let dx = -4; dx <= 4; dx++) {
          const x = cx + dx;
          const y = cy + dy;
          if (x < 0 || y < 0 || x >= size || y >= size) continue;
          const dist = Math.max(Math.abs(dx), Math.abs(dy));
          set(x, y, dist !== 2 && dist !== 4);
        }
      }
    };
    finder(3, 3);
    finder(size - 4, 3);
    finder(3, size - 4);
    const al = VERSIONS[v].align;
    for (let i = 0; i < al.length; i++) {
      for (let j = 0; j < al.length; j++) {
        if ((i === 0 && j === 0) || (i === 0 && j === al.length - 1) || (i === al.length - 1 && j === 0)) continue;
        for (let dy = -2; dy <= 2; dy++) {
          for (let dx = -2; dx <= 2; dx++) set(al[i] + dx, al[j] + dy, Math.max(Math.abs(dx), Math.abs(dy)) !== 1);
        }
      }
    }
    const fmt = formatBits(mask);
    const bit = (val, i) => ((val >>> i) & 1) !== 0;
    for (let i = 0; i <= 5; i++) set(8, i, bit(fmt, i));
    set(8, 7, bit(fmt, 6));
    set(8, 8, bit(fmt, 7));
    set(7, 8, bit(fmt, 8));
    for (let i = 9; i < 15; i++) set(14 - i, 8, bit(fmt, i));
    for (let i = 0; i < 8; i++) set(size - 1 - i, 8, bit(fmt, i));
    for (let i = 8; i < 15; i++) set(8, size - 15 + i, bit(fmt, i));
    set(8, size - 8, true);
    if (v >= 7) {
      let rem = v;
      for (let i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >>> 11) * 0x1f25);
      const vb = (v << 12) | rem;
      for (let i = 0; i < 18; i++) {
        const a = size - 11 + (i % 3);
        const b = Math.floor(i / 3);
        set(a, b, bit(vb, i));
        set(b, a, bit(vb, i));
      }
    }
    let i = 0;
    for (let right = size - 1; right >= 1; right -= 2) {
      if (right === 6) right = 5;
      for (let vert = 0; vert < size; vert++) {
        for (let j = 0; j < 2; j++) {
          const x = right - j;
          const upward = ((right + 1) & 2) === 0;
          const y = upward ? size - 1 - vert : vert;
          if (!fn[y][x] && i < codewords.length * 8) {
            m[y][x] = bit(codewords[i >>> 3], 7 - (i & 7));
            i++;
          }
        }
      }
    }
    for (let y = 0; y < size; y++) {
      for (let x = 0; x < size; x++) {
        if (fn[y][x]) continue;
        let inv;
        switch (mask) {
          case 0: inv = (x + y) % 2 === 0; break;
          case 1: inv = y % 2 === 0; break;
          case 2: inv = x % 3 === 0; break;
          case 3: inv = (x + y) % 3 === 0; break;
          case 4: inv = (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0; break;
          case 5: inv = ((x * y) % 2) + ((x * y) % 3) === 0; break;
          case 6: inv = (((x * y) % 2) + ((x * y) % 3)) % 2 === 0; break;
          default: inv = (((x + y) % 2) + ((x * y) % 3)) % 2 === 0;
        }
        if (inv) m[y][x] = !m[y][x];
      }
    }
    return m;
  }

  function formatBits(mask) {
    const data = (0 << 3) | mask;
    let rem = data;
    for (let i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
    return ((data << 10) | rem) ^ 0x5412;
  }

  function penalty(m) {
    const size = m.length;
    let score = 0;
    const lines = [];
    for (let y = 0; y < size; y++) lines.push(m[y]);
    for (let x = 0; x < size; x++) lines.push(m.map(r => r[x]));
    for (const line of lines) {
      let run = 1;
      for (let i = 1; i <= line.length; i++) {
        if (i < line.length && line[i] === line[i - 1]) {
          run++;
        } else {
          if (run >= 5) score += 3 + (run - 5);
          run = 1;
        }
      }
      const s = line.map(b => (b ? "1" : "0")).join("");
      let idx = -1;
      while ((idx = s.indexOf("1011101", idx + 1)) !== -1) {
        const before = s.slice(Math.max(0, idx - 4), idx);
        const after = s.slice(idx + 7, idx + 11);
        if ((idx < 4 || before === "0000") || (idx + 11 > s.length || after === "0000")) score += 40;
      }
    }
    for (let y = 0; y < size - 1; y++) {
      for (let x = 0; x < size - 1; x++) {
        const c = m[y][x];
        if (c === m[y][x + 1] && c === m[y + 1][x] && c === m[y + 1][x + 1]) score += 3;
      }
    }
    let dark = 0;
    m.forEach(r => r.forEach(b => b && dark++));
    const total = size * size;
    score += Math.floor(Math.abs(dark * 20 - total * 10) / total) * 10;
    return score;
  }

  function encode(text) {
    const bytes = utf8(text);
    let v = 1;
    while (v <= 10 && dataCapacity(v) < bytes.length + (v < 10 ? 2 : 3)) v++;
    if (v > 10) throw new Error("qr: too long");
    const cw = interleave(encodeData(bytes, v), v);
    let best = null;
    let bestScore = Infinity;
    for (let mask = 0; mask < 8; mask++) {
      const m = build(v, cw, mask);
      const p = penalty(m);
      if (p < bestScore) {
        bestScore = p;
        best = m;
      }
    }
    return best;
  }

  function svg(text, label) {
    const m = encode(text);
    const size = m.length;
    const quiet = 4;
    const dim = size + quiet * 2;
    let path = "";
    for (let y = 0; y < size; y++) {
      for (let x = 0; x < size; x++) if (m[y][x]) path += "M" + (x + quiet) + "," + (y + quiet) + "h1v1h-1z";
    }
    const ns = "http://www.w3.org/2000/svg";
    const s = document.createElementNS(ns, "svg");
    s.setAttribute("viewBox", "0 0 " + dim + " " + dim);
    s.setAttribute("class", "qr");
    s.setAttribute("role", "img");
    if (label) s.setAttribute("aria-label", label);
    s.setAttribute("shape-rendering", "crispEdges");
    const bg = document.createElementNS(ns, "rect");
    bg.setAttribute("width", dim);
    bg.setAttribute("height", dim);
    bg.setAttribute("fill", "#fff");
    const fg = document.createElementNS(ns, "path");
    fg.setAttribute("d", path);
    fg.setAttribute("fill", "#000");
    s.appendChild(bg);
    s.appendChild(fg);
    return s;
  }

  return { encode, svg };
})();

if (typeof module !== "undefined") module.exports = QR;
