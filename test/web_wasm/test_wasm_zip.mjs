import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

// 1. Load native JSZip drop-in into globalThis
const jszipSrc = fs.readFileSync('src/network/html/js/jszip.min.js', 'utf8');
vm.runInThisContext(jszipSrc);
assert.equal(typeof globalThis.JSZip, 'function', 'JSZip global defined');

// 2. Load MoonBit wasm-gc binary
const wasmBytes = fs.readFileSync('src/network/html/js/aozora.wasm');
const { instance } = await WebAssembly.instantiate(wasmBytes);
const wasm = instance.exports;

const sample = [
  '吾輩は猫である',
  '夏目漱石',
  '',
  '-------------------------------------------------------',
  '【テキスト中に現れる記号について】',
  '《》：ルビ',
  '-------------------------------------------------------',
  '',
  '［＃３字下げ］一［＃「一」は大見出し］',
  '吾輩《わがはい》は猫である。名前はまだ無い。',
  '｜先生《せんせい》［＃「先生」に傍点］は言った。',
  '［＃２字下げ］字下げの行。',
  '［＃改ページ］',
  '二章目の本文。',
].join('\n');

const enc = new TextEncoder();
const txtB = enc.encode(sample);
const titleB = enc.encode('neko');
const uidB = enc.encode('urn:uuid:test-1234');
wasm.in_alloc(txtB.length + titleB.length + uidB.length);
let off = 0;
for (const b of txtB) wasm.in_set(off++, b);
for (const b of titleB) wasm.in_set(off++, b);
for (const b of uidB) wasm.in_set(off++, b);
const outLen = wasm.convert_run(txtB.length, titleB.length, uidB.length);
assert.ok(outLen > 500, `EPUB output length ${outLen} > 500`);
const epubBytes = new Uint8Array(outLen);
for (let i = 0; i < outLen; i++) epubBytes[i] = wasm.out_get(i);

// 3. Parse MoonBit-generated EPUB using native JSZip.loadAsync
const zip = await globalThis.JSZip.loadAsync(epubBytes);
assert.equal(await zip.files['mimetype'].async('string'), 'application/epub+zip');
const opf = await zip.files['OEBPS/content.opf'].async('string');
assert.ok(opf.includes('<dc:title>吾輩は猫である</dc:title>'), 'OPF title');
assert.ok(opf.includes('<dc:creator>夏目漱石</dc:creator>'), 'OPF author');
const ch1 = await zip.files['OEBPS/chapter_001.xhtml'].async('string');
assert.ok(ch1.includes('<ruby>吾輩<rt>わがはい</rt></ruby>'), 'implicit kanji ruby');
assert.ok(ch1.includes('<em class="sesame"><ruby>先生<rt>せんせい</rt></ruby></em>') || ch1.includes('<em class="sesame">'), 'emphasis');
assert.ok(ch1.includes('text-indent:2em'), 'indent');
assert.ok(!ch1.includes('テキスト中に現れる記号について'), 'symbol block stripped');
const ch2 = await zip.files['OEBPS/chapter_002.xhtml'].async('string');
assert.ok(ch2.includes('二章目の本文。'), 'pagebreak split into chapter 2');

// 4. Round-trip JSZip writer (STORE + DEFLATE) -> JSZip.loadAsync
const out = new globalThis.JSZip();
out.file('mimetype', 'application/epub+zip', { compression: 'STORE' });
out.file('OEBPS/test.xhtml', ch1, { compression: 'DEFLATE', compressionOptions: { level: 1 } });
const blob = await out.generateAsync({ type: 'blob', mimeType: 'application/epub+zip' });
const zip2 = await globalThis.JSZip.loadAsync(blob);
assert.equal(await zip2.file('mimetype').async('string'), 'application/epub+zip');
assert.equal(await zip2.file('OEBPS/test.xhtml').async('string'), ch1);

console.log(`E2E PASSED: aozora.wasm (${wasmBytes.length} B) + native JSZip (${jszipSrc.length} B)`);
