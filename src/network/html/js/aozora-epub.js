// 青空文庫形式 TXT → EPUB3 変換 + XTC ディザリング + SVG 修正 (MoonBit wasm-gc バックエンド)
(function () {
  'use strict';

  var wasmPromise = null;
  var wasmInst = null;

  function loadWasm() {
    if (!wasmPromise) {
      wasmPromise = fetch('/js/aozora.wasm')
        .then(function (r) {
          if (!r.ok) throw new Error('aozora.wasm load failed: ' + r.status);
          return r.arrayBuffer();
        })
        .then(function (buf) { return WebAssembly.instantiate(buf); })
        .then(function (res) { wasmInst = res.instance.exports; return wasmInst; });
    }
    return wasmPromise;
  }

  function decodeTxtAuto(buf) {
    var u8 = new Uint8Array(buf);
    if (u8.length >= 3 && u8[0] === 0xef && u8[1] === 0xbb && u8[2] === 0xbf) {
      try {
        return { text: new TextDecoder('utf-8', { fatal: true }).decode(buf), encoding: 'utf-8-bom' };
      } catch (e) {}
    }
    try {
      return { text: new TextDecoder('utf-8', { fatal: true }).decode(buf), encoding: 'utf-8' };
    } catch (e) {
      try {
        return { text: new TextDecoder('shift_jis', { fatal: true }).decode(buf), encoding: 'shift_jis' };
      } catch (e2) {
        throw new Error('文字コードを判別できませんでした (UTF-8 / Shift_JIS どちらでも不正なバイトを検出)。');
      }
    }
  }

  function makeUid() {
    if (typeof crypto !== 'undefined' && typeof crypto.randomUUID === 'function') {
      return 'urn:uuid:' + crypto.randomUUID();
    }
    var s = '';
    for (var i = 0; i < 32; i++) s += Math.floor(Math.random() * 16).toString(16);
    return 'urn:uuid:' + s.slice(0, 8) + '-' + s.slice(8, 12) + '-' + s.slice(12, 16) + '-' + s.slice(16, 20) + '-' + s.slice(20, 32);
  }

  function runBytes(wasm, u8, fn) {
    wasm.in_alloc(u8.length);
    for (var i = 0; i < u8.length; i++) wasm.in_set(i, u8[i]);
    var n = fn(u8.length);
    if (n <= 0) return null;
    var out = new Uint8Array(n);
    for (var j = 0; j < n; j++) out[j] = wasm.out_get(j);
    return out;
  }

  async function convertTxtToEpub(file, progressCallback) {
    var cb = typeof progressCallback === 'function' ? progressCallback : function () {};
    cb(0.1);
    var results = await Promise.all([file.arrayBuffer(), loadWasm()]);
    var decoded = decodeTxtAuto(results[0]);
    var wasm = results[1];
    cb(0.3);

    var enc = new TextEncoder();
    var txtBytes = enc.encode(decoded.text);
    var titleBytes = enc.encode(file.name.replace(/\.txt$/i, ''));
    var uidBytes = enc.encode(makeUid());
    var total = txtBytes.length + titleBytes.length + uidBytes.length;

    wasm.in_alloc(total);
    var off = 0;
    for (var i = 0; i < txtBytes.length; i++) wasm.in_set(off++, txtBytes[i]);
    for (var j = 0; j < titleBytes.length; j++) wasm.in_set(off++, titleBytes[j]);
    for (var k = 0; k < uidBytes.length; k++) wasm.in_set(off++, uidBytes[k]);

    cb(0.6);
    var outLen = wasm.convert_run(txtBytes.length, titleBytes.length, uidBytes.length);
    if (outLen <= 0) throw new Error('本文が空です。');

    var out = new Uint8Array(outLen);
    for (var m = 0; m < outLen; m++) out[m] = wasm.out_get(m);
    cb(1.0);
    return {
      blob: new Blob([out], { type: 'application/epub+zip' }),
      name: file.name.replace(/\.txt$/i, '.epub'),
      encoding: decoded.encoding,
    };
  }

  async function xtcDitherPage(rgba, w, h) {
    var wasm = wasmInst || await loadWasm();
    return runBytes(wasm, rgba, function () { return wasm.xtc_dither_run(w, h); });
  }

  function runSvgFixSync(content, exportName) {
    if (!wasmInst) return null;
    var u8 = new TextEncoder().encode(content);
    var res = runBytes(wasmInst, u8, function (len) { return wasmInst[exportName](len); });
    return res ? new TextDecoder('utf-8').decode(res) : null;
  }

  // Preload wasm in background so sync SVG fixers are ready immediately
  if (typeof fetch === 'function') loadWasm().catch(function () {});

  window.AozoraEpub = {
    loadWasm: loadWasm,
    decodeTxtAuto: decodeTxtAuto,
    convertTxtToEpub: convertTxtToEpub,
    xtcDitherPage: xtcDitherPage,
    fixSvgCover: function (c) { return runSvgFixSync(c, 'fix_svg_cover_run'); },
    fixSvgImages: function (c) { return runSvgFixSync(c, 'fix_svg_images_run'); },
  };
})();
