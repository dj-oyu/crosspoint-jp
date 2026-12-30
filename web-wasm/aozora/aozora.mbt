// Ultra-minimal MoonBit wasm-gc Aozora TXT -> EPUB3 + ZIP/CRC32.
// Uses ONLY FixedArray[Byte] (zero Array[T] monomorphization, zero String/UTF-16, zero tuples!).

priv struct Buf {
  mut d : FixedArray[Byte]
  mut n : Int
}

fn buf_new(cap : Int) -> Buf {
  { d: FixedArray::make(cap, b'\x00'), n: 0 }
}

fn buf_grow(b : Buf, need : Int) -> Unit {
  let req = b.n + need
  if req <= b.d.length() {
    return
  }
  let mut cap = b.d.length() * 2
  while cap < req {
    cap = cap * 2
  }
  let nd = FixedArray::make(cap, b'\x00')
  for i = 0; i < b.n; i = i + 1 {
    nd[i] = b.d[i]
  }
  b.d = nd
}

fn put1(b : Buf, v : Byte) -> Unit {
  buf_grow(b, 1)
  b.d[b.n] = v
  b.n += 1
}

fn put_u16(b : Buf, v : Int) -> Unit {
  buf_grow(b, 2)
  let p = b.n
  b.d[p] = (v & 0xFF).to_byte()
  b.d[p + 1] = ((v >> 8) & 0xFF).to_byte()
  b.n = p + 2
}

fn put_u32(b : Buf, v : Int) -> Unit {
  buf_grow(b, 4)
  let p = b.n
  b.d[p] = (v & 0xFF).to_byte()
  b.d[p + 1] = ((v >> 8) & 0xFF).to_byte()
  b.d[p + 2] = ((v >> 16) & 0xFF).to_byte()
  b.d[p + 3] = ((v >> 24) & 0xFF).to_byte()
  b.n = p + 4
}

fn get_i32(d : FixedArray[Byte], p : Int) -> Int {
  d[p].to_int() | (d[p + 1].to_int() << 8) | (d[p + 2].to_int() << 16) | (d[p + 3].to_int() << 24)
}

fn put_bytes(b : Buf, src : Bytes) -> Unit {
  let m = src.length()
  buf_grow(b, m)
  let p = b.n
  for i = 0; i < m; i = i + 1 {
    b.d[p + i] = src[i]
  }
  b.n = p + m
}

fn put_slice(b : Buf, src : Bytes, lo : Int, hi : Int) -> Unit {
  let m = hi - lo
  if m <= 0 { return }
  buf_grow(b, m)
  let p = b.n
  for i = 0; i < m; i = i + 1 {
    b.d[p + i] = src[lo + i]
  }
  b.n = p + m
}

fn put_fslice(b : Buf, src : FixedArray[Byte], lo : Int, hi : Int) -> Unit {
  let m = hi - lo
  if m <= 0 { return }
  buf_grow(b, m)
  let p = b.n
  for i = 0; i < m; i = i + 1 {
    b.d[p + i] = src[lo + i]
  }
  b.n = p + m
}

fn put_dec(b : Buf, v : Int) -> Unit {
  if v >= 10 { put_dec(b, v / 10) }
  put1(b, (0x30 + (v % 10)).to_byte())
}

fn put_pad3(b : Buf, v : Int) -> Unit {
  buf_grow(b, 3)
  let p = b.n
  b.d[p] = (0x30 + ((v / 100) % 10)).to_byte()
  b.d[p + 1] = (0x30 + ((v / 10) % 10)).to_byte()
  b.d[p + 2] = (0x30 + (v % 10)).to_byte()
  b.n = p + 3
}

fn eq_at(b : Bytes, pos : Int, pat : Bytes) -> Bool {
  let m = pat.length()
  if pos < 0 || pos + m > b.length() { return false }
  for j = 0; j < m; j = j + 1 {
    if b[pos + j] != pat[j] { return false }
  }
  true
}

fn find_b(b : Bytes, lo : Int, hi : Int, pat : Bytes) -> Int {
  let m = pat.length()
  let end = hi - m
  for i = lo; i <= end; i = i + 1 {
    let mut ok = true
    for j = 0; j < m; j = j + 1 {
      if b[i + j] != pat[j] { ok = false; break }
    }
    if ok { return i }
  }
  -1
}

// UTF-8 decode: writes byte length to g_clen, returns codepoint.
let g_clen : Ref[Int] = { val: 1 }

fn utf8_cp(b : Bytes, pos : Int, hi : Int) -> Int {
  let b0 = b[pos].to_int()
  if b0 < 0x80 {
    g_clen.val = 1; b0
  } else if b0 < 0xE0 && pos + 1 < hi {
    g_clen.val = 2; ((b0 & 0x1F) << 6) | (b[pos + 1].to_int() & 0x3F)
  } else if b0 < 0xF0 && pos + 2 < hi {
    g_clen.val = 3; ((b0 & 0x0F) << 12) | ((b[pos + 1].to_int() & 0x3F) << 6) | (b[pos + 2].to_int() & 0x3F)
  } else if pos + 3 < hi {
    g_clen.val = 4; ((b0 & 0x07) << 18) | ((b[pos + 1].to_int() & 0x3F) << 12) | ((b[pos + 2].to_int() & 0x3F) << 6) | (b[pos + 3].to_int() & 0x3F)
  } else {
    g_clen.val = 1; b0
  }
}

fn is_kanji(cp : Int) -> Bool {
  (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
  cp == 0x3005 || cp == 0x3007 || cp == 0x30F6
}

fn is_ws(c : Byte) -> Bool {
  c == b' ' || c == b'\t' || c == b'\r' || c == b'\n'
}

fn trim_lo(b : Bytes, lo : Int, hi : Int) -> Int {
  let mut l = lo
  while l < hi && is_ws(b[l]) { l += 1 }
  l
}

fn trim_hi(b : Bytes, lo : Int, hi : Int) -> Int {
  let mut h = hi
  while h > lo && is_ws(b[h - 1]) { h -= 1 }
  h
}

fn is_dash(b : Bytes, lo : Int, hi : Int) -> Bool {
  if hi - lo < 7 { return false }
  for i = lo; i < hi; i = i + 1 {
    if b[i] != b'-' { return false }
  }
  true
}

fn put_xml_b(out : Buf, b : Bytes, lo : Int, hi : Int) -> Unit {
  for i = lo; i < hi; i = i + 1 {
    let c = b[i]
    let v = c.to_int()
    if (v <= 8) || v == 11 || v == 12 || (v >= 14 && v <= 31) { continue }
    if c == b'&' { put_bytes(out, b"&amp;") }
    else if c == b'<' { put_bytes(out, b"&lt;") }
    else if c == b'>' { put_bytes(out, b"&gt;") }
    else if c == b'"' { put_bytes(out, b"&quot;") }
    else if c == b'\'' { put_bytes(out, b"&apos;") }
    else { put1(out, c) }
  }
}

fn put_xml_f(out : Buf, d : FixedArray[Byte], lo : Int, hi : Int) -> Unit {
  for i = lo; i < hi; i = i + 1 {
    let c = d[i]
    let v = c.to_int()
    if (v <= 8) || v == 11 || v == 12 || (v >= 14 && v <= 31) { continue }
    if c == b'&' { put_bytes(out, b"&amp;") }
    else if c == b'<' { put_bytes(out, b"&lt;") }
    else if c == b'>' { put_bytes(out, b"&gt;") }
    else if c == b'"' { put_bytes(out, b"&quot;") }
    else if c == b'\'' { put_bytes(out, b"&apos;") }
    else { put1(out, c) }
  }
}

let p_pipe : Bytes = b"\xEF\xBD\x9C"
let p_lr : Bytes = b"\xE3\x80\x8A"
let p_rr : Bytes = b"\xE3\x80\x8B"
let p_anno : Bytes = b"\xEF\xBC\xBB\xEF\xBC\x83"
let p_rbr : Bytes = b"\xEF\xBC\xBD"
let p_lq : Bytes = b"\xE3\x80\x8C"
let p_rq : Bytes = b"\xE3\x80\x8D"
let p_ses : Bytes = b"\xE3\x81\xAB\xE5\x82\x8D\xE7\x82\xB9"
let p_cir : Bytes = b"\xE3\x81\xAB\xE4\xB8\xB8\xE5\x82\x8D\xE7\x82\xB9"
let p_pb : Bytes = b"\xEF\xBC\xBB\xEF\xBC\x83\xE6\x94\xB9\xE3\x83\x9A\xE3\x83\xBC\xE3\x82\xB8\xEF\xBC\xBD"
let p_jis : Bytes = b"\xE5\xAD\x97\xE4\xB8\x8B\xE3\x81\x92\xEF\xBC\xBD"
let p_ha : Bytes = b"\xE3\x81\xAF"
let p_mid : Bytes = b"\xE8\xA6\x8B\xE5\x87\xBA\xE3\x81\x97\xEF\xBC\xBD"
let p_sym : Bytes = b"\xE3\x80\x90\xE3\x83\x86\xE3\x82\xAD\xE3\x82\xB9\xE3\x83\x88\xE4\xB8\xAD\xE3\x81\xAB\xE7\x8F\xBE\xE3\x82\x8C\xE3\x82\x8B\xE8\xA8\x98\xE5\x8F\xB7\xE3\x81\xAB\xE3\x81\xA4\xE3\x81\x84\xE3\x81\xA6\xE3\x80\x91"

fn put_ruby(out : Buf, b : Bytes, blo : Int, bhi : Int, rlo : Int, rhi : Int, plain : Bool) -> Unit {
  if plain {
    put_slice(out, b, blo, bhi)
  } else {
    put_bytes(out, b"<ruby>")
    put_xml_b(out, b, blo, bhi)
    put_bytes(out, b"<rt>")
    put_xml_b(out, b, rlo, rhi)
    put_bytes(out, b"</rt></ruby>")
  }
}

fn render_inline(out : Buf, b : Bytes, lo : Int, hi : Int, plain : Bool) -> Unit {
  let mut i = lo
  while i < hi {
    if eq_at(b, i, p_pipe) {
      let lr = find_b(b, i + 3, hi, p_lr)
      if lr > i + 3 {
        let rr = find_b(b, lr + 3, hi, p_rr)
        if rr > lr + 3 {
          put_ruby(out, b, i + 3, lr, lr + 3, rr, plain)
          i = rr + 3; continue
        }
      }
    }
    let cp = utf8_cp(b, i, hi)
    let cl = g_clen.val
    if is_kanji(cp) {
      let mut k = i + cl
      while k < hi && is_kanji(utf8_cp(b, k, hi)) { k += g_clen.val }
      if eq_at(b, k, p_lr) {
        let rr = find_b(b, k + 3, hi, p_rr)
        if rr > k + 3 {
          put_ruby(out, b, i, k, k + 3, rr, plain)
          i = rr + 3; continue
        }
      }
    }
    if eq_at(b, i, p_anno) {
      let rb = find_b(b, i + 6, hi, p_rbr)
      if rb > i + 6 {
        if eq_at(b, i + 6, p_lq) {
          let rq = find_b(b, i + 9, rb, p_rq)
          if rq > i + 9 {
            let slo = rq + 3
            let is_s = rb - slo == p_ses.length() && eq_at(b, slo, p_ses)
            let is_c = rb - slo == p_cir.length() && eq_at(b, slo, p_cir)
            if is_s || is_c {
              let tmp = buf_new(32)
              if plain { put_slice(tmp, b, i + 9, rq) } else { put_xml_b(tmp, b, i + 9, rq) }
              if out.n >= tmp.n {
                let mut same = true
                let base = out.n - tmp.n
                for j = 0; j < tmp.n; j = j + 1 {
                  if out.d[base + j] != tmp.d[j] { same = false; break }
                }
                if same { out.n = base }
              }
              if plain {
                render_inline(out, b, i + 9, rq, true)
              } else {
                put_bytes(out, if is_s { b"<em class=\"sesame\">" } else { b"<em class=\"circle\">" })
                render_inline(out, b, i + 9, rq, false)
                put_bytes(out, b"</em>")
              }
              i = rb + 3; continue
            }
          }
        }
        i = rb + 3; continue
      }
    }
    if plain { put_slice(out, b, i, i + cl) } else { put_xml_b(out, b, i, i + cl) }
    i += cl
  }
}

let g_rest : Ref[Int] = { val: 0 }

fn match_indent(b : Bytes, lo : Int, hi : Int) -> Int {
  if !eq_at(b, lo, p_anno) { return -1 }
  let mut i = lo + 6
  let mut val = 0
  let mut digs = 0
  while i < hi {
    let cp = utf8_cp(b, i, hi)
    if cp >= 0x30 && cp <= 0x39 { val = val * 10 + (cp - 0x30); digs += 1; i += g_clen.val }
    else if cp >= 0xFF10 && cp <= 0xFF19 { val = val * 10 + (cp - 0xFF10); digs += 1; i += g_clen.val }
    else { break }
  }
  if digs > 0 && eq_at(b, i, p_jis) {
    g_rest.val = i + p_jis.length(); val
  } else { -1 }
}

let g_h_apos : Ref[Int] = { val: 0 }
let g_h_ql : Ref[Int] = { val: 0 }
let g_h_qh : Ref[Int] = { val: 0 }
let g_h_end : Ref[Int] = { val: 0 }

fn find_heading(b : Bytes, lo : Int, hi : Int) -> Bool {
  let mut s = lo
  while s < hi {
    let pos = find_b(b, s, hi, p_anno)
    if pos < 0 { break }
    if eq_at(b, pos + 6, p_lq) {
      let rq = find_b(b, pos + 9, hi, p_rq)
      if rq > pos + 9 && eq_at(b, rq + 3, p_ha) {
        let sz = utf8_cp(b, rq + 6, hi)
        if (sz == 0x5927 || sz == 0x4E2D || sz == 0x5C0F) && eq_at(b, rq + 6 + g_clen.val, p_mid) {
          g_h_apos.val = pos; g_h_ql.val = pos + 9; g_h_qh.val = rq
          g_h_end.val = rq + 6 + g_clen.val + p_mid.length()
          return true
        }
      }
    }
    s = pos + 6
  }
  false
}

fn crc32_f(d : FixedArray[Byte], lo : Int, hi : Int) -> Int {
  let mut crc : UInt = 0xFFFFFFFFU
  for i = lo; i < hi; i = i + 1 {
    crc = crc ^ d[i].to_uint()
    for _j = 0; _j < 8; _j = _j + 1 {
      crc = if (crc & 1U) != 0U { (crc >> 1) ^ 0xEDB88320U } else { crc >> 1 }
    }
  }
  (crc ^ 0xFFFFFFFFU).reinterpret_as_int()
}

fn zip_add(zip : Buf, cd : Buf, name : FixedArray[Byte], nlo : Int, nhi : Int,
           data : FixedArray[Byte], dlo : Int, dhi : Int) -> Unit {
  let off = zip.n
  let crc = crc32_f(data, dlo, dhi)
  let sz = dhi - dlo
  let nl = nhi - nlo
  // Local file header
  put_u32(zip, 0x04034B50)
  put_u16(zip, 20); put_u16(zip, 0x0800); put_u16(zip, 0); put_u32(zip, 0)
  put_u32(zip, crc); put_u32(zip, sz); put_u32(zip, sz)
  put_u16(zip, nl); put_u16(zip, 0)
  put_fslice(zip, name, nlo, nhi)
  put_fslice(zip, data, dlo, dhi)
  // Central directory entry
  put_u32(cd, 0x02014B50)
  put_u16(cd, 20); put_u16(cd, 20); put_u16(cd, 0x0800); put_u16(cd, 0); put_u32(cd, 0)
  put_u32(cd, crc); put_u32(cd, sz); put_u32(cd, sz)
  put_u16(cd, nl); put_u32(cd, 0); put_u32(cd, 0); put_u32(cd, 0)
  put_u32(cd, off)
  put_fslice(cd, name, nlo, nhi)
}

fn zip_add_lit(zip : Buf, cd : Buf, name : Bytes, data : Bytes) -> Unit {
  let nb = buf_new(name.length()); put_bytes(nb, name)
  let db = buf_new(data.length()); put_bytes(db, data)
  zip_add(zip, cd, nb.d, 0, nb.n, db.d, 0, db.n)
}

pub fn convert_aozora_utf8(input : Bytes, fallback_title : Bytes, uid : Bytes) -> Bytes {
  // Store line (lo, hi) pairs packed as 8 bytes each in a Buf
  let lines = buf_new(256)
  let n = input.length()
  let mut start = 0
  for i = 0; i <= n; i = i + 1 {
    if i == n || input[i] == b'\n' {
      let end = if i > start && input[i - 1] == b'\r' { i - 1 } else { i }
      put_u32(lines, start); put_u32(lines, end)
      start = i + 1
    }
  }
  let lcount = lines.n / 8

  // Extract title/author
  let l1a = if lcount > 0 { trim_lo(input, get_i32(lines.d, 0), get_i32(lines.d, 4)) } else { 0 }
  let l1b = if lcount > 0 { trim_hi(input, l1a, get_i32(lines.d, 4)) } else { 0 }
  let l2a = if lcount > 1 { trim_lo(input, get_i32(lines.d, 8), get_i32(lines.d, 12)) } else { 0 }
  let l2b = if lcount > 1 { trim_hi(input, l2a, get_i32(lines.d, 12)) } else { 0 }
  let l3a = if lcount > 2 { trim_lo(input, get_i32(lines.d, 16), get_i32(lines.d, 20)) } else { 0 }
  let l3b = if lcount > 2 { trim_hi(input, l3a, get_i32(lines.d, 20)) } else { 0 }

  let title = buf_new(64)
  let author = buf_new(32)
  if l1b > l1a && l2b > l2a && l3b == l3a {
    put_slice(title, input, l1a, l1b); put_slice(author, input, l2a, l2b)
  } else if l1b > l1a && l2b == l2a {
    put_slice(title, input, l1a, l1b); put_bytes(author, b"\xE4\xB8\x8D\xE6\x98\x8E")
  } else {
    put_bytes(title, fallback_title); put_bytes(author, b"\xE4\xB8\x8D\xE6\x98\x8E")
  }

  // Filter symbol block
  let kept = buf_new(lines.n + 8)
  let mut in_blk = false
  let mut blk_start = 0
  let mut blk_sym = false
  for i = 0; i < lcount; i = i + 1 {
    let lo = get_i32(lines.d, i * 8); let hi = get_i32(lines.d, i * 8 + 4)
    if !in_blk && is_dash(input, lo, hi) {
      in_blk = true; blk_start = i; blk_sym = false
    } else if in_blk {
      if find_b(input, lo, hi, p_sym) >= 0 { blk_sym = true }
      if is_dash(input, lo, hi) {
        if !blk_sym {
          for j = blk_start; j <= i; j = j + 1 {
            put_u32(kept, get_i32(lines.d, j * 8)); put_u32(kept, get_i32(lines.d, j * 8 + 4))
          }
        }
        in_blk = false
      }
    } else {
      put_u32(kept, lo); put_u32(kept, hi)
    }
  }
  if in_blk {
    for j = blk_start; j < lcount; j = j + 1 {
      put_u32(kept, get_i32(lines.d, j * 8)); put_u32(kept, get_i32(lines.d, j * 8 + 4))
    }
  }
  let kcount = kept.n / 8

  let mut body_start = 0
  for i = 0; i < kcount; i = i + 1 {
    let lo = get_i32(kept.d, i * 8); let hi = get_i32(kept.d, i * 8 + 4)
    if trim_lo(input, lo, hi) == hi { body_start = i + 1; break }
  }

  // Write ZIP entries directly as chapters flush!
  let zip = buf_new(4096)
  let cd = buf_new(512)
  let mut entry_count = 0

  // mimetype MUST be first
  zip_add_lit(zip, cd, b"mimetype", b"application/epub+zip"); entry_count += 1
  zip_add_lit(zip, cd, b"META-INF/container.xml",
    b"<?xml version=\"1.0\" encoding=\"UTF-8\"?><container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>")
  entry_count += 1
  zip_add_lit(zip, cd, b"OEBPS/style.css",
    b"html{writing-mode:vertical-rl;-epub-writing-mode:vertical-rl;-webkit-writing-mode:vertical-rl}ruby rt{font-size:0.5em}em.sesame{font-style:normal;text-emphasis:sesame;-webkit-text-emphasis:sesame}em.circle{font-style:normal;text-emphasis:circle;-webkit-text-emphasis:circle}p[style*=\"text-indent\"]{margin:0;padding:0}")
  entry_count += 1

  let nav_items = buf_new(256)
  let mut ch_count = 0
  let cur_t = buf_new(64)
  let cur_th = buf_new(128)
  let cur_b = buf_new(1024)
  let mut cur_has = false

  fn flush_ch() -> Unit {
    if cur_t.n > 0 || cur_has {
      ch_count += 1
      let xhtml = buf_new(cur_b.n + 256)
      put_bytes(xhtml, b"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"ja\"><head><meta charset=\"UTF-8\"/><title>")
      put_xml_f(xhtml, cur_t.d, 0, cur_t.n)
      put_bytes(xhtml, b"</title><link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/></head><body>\n")
      if cur_th.n > 0 {
        put_bytes(xhtml, b"<p><b>"); put_fslice(xhtml, cur_th.d, 0, cur_th.n); put_bytes(xhtml, b"</b></p>\n")
      }
      put_fslice(xhtml, cur_b.d, 0, cur_b.n)
      put_bytes(xhtml, b"\n</body></html>")
      let fname = buf_new(32)
      put_bytes(fname, b"OEBPS/chapter_"); put_pad3(fname, ch_count); put_bytes(fname, b".xhtml")
      zip_add(zip, cd, fname.d, 0, fname.n, xhtml.d, 0, xhtml.n)
      entry_count += 1
      // Append TOC item
      put_bytes(nav_items, b"<li><a href=\"chapter_"); put_pad3(nav_items, ch_count); put_bytes(nav_items, b".xhtml\">")
      if cur_t.n > 0 {
        put_xml_f(nav_items, cur_t.d, 0, cur_t.n)
      } else {
        put_xml_f(nav_items, title.d, 0, title.n); put_bytes(nav_items, b" - "); put_dec(nav_items, ch_count)
      }
      put_bytes(nav_items, b"</a></li>")
    }
    cur_t.n = 0; cur_th.n = 0; cur_b.n = 0; cur_has = false
  }

  for i = body_start; i < kcount; i = i + 1 {
    let lo = get_i32(kept.d, i * 8); let hi = get_i32(kept.d, i * 8 + 4)
    let ta = trim_lo(input, lo, hi); let tb = trim_hi(input, ta, hi)
    if ta == tb { put_bytes(cur_b, b"<br/>\n"); continue }
    if tb - ta == p_pb.length() && eq_at(input, ta, p_pb) { flush_ch(); continue }
    let ind = match_indent(input, lo, hi)
    if ind >= 0 {
      let rlo = g_rest.val
      if find_heading(input, rlo, hi) && g_h_end.val == hi && g_h_apos.val > rlo {
        flush_ch()
        render_inline(cur_t, input, rlo, g_h_apos.val, true)
        render_inline(cur_th, input, rlo, g_h_apos.val, false)
      } else {
        put_bytes(cur_b, b"<p style=\"text-indent:"); put_dec(cur_b, ind); put_bytes(cur_b, b"em\">")
        render_inline(cur_b, input, rlo, hi, false); put_bytes(cur_b, b"</p>")
        cur_has = true
      }
      continue
    }
    if find_heading(input, lo, hi) {
      flush_ch()
      let apos = g_h_apos.val; let aend = g_h_end.val
      if trim_lo(input, lo, apos) < apos || trim_lo(input, aend, hi) < hi {
        render_inline(cur_t, input, lo, apos, true); render_inline(cur_t, input, aend, hi, true)
        render_inline(cur_th, input, lo, apos, false); render_inline(cur_th, input, aend, hi, false)
      } else {
        render_inline(cur_t, input, g_h_ql.val, g_h_qh.val, true)
        render_inline(cur_th, input, g_h_ql.val, g_h_qh.val, false)
      }
      continue
    }
    put_bytes(cur_b, b"<p>"); render_inline(cur_b, input, lo, hi, false); put_bytes(cur_b, b"</p>")
    cur_has = true
  }
  flush_ch()

  if ch_count == 0 { return Bytes::make(0, b'\x00') }

  // OPF + Nav
  let opf = buf_new(512)
  put_bytes(opf, b"<?xml version=\"1.0\" encoding=\"UTF-8\"?><package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"uid\" xml:lang=\"ja\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"uid\">")
  put_xml_b(opf, uid, 0, uid.length())
  put_bytes(opf, b"</dc:identifier><dc:title>"); put_xml_f(opf, title.d, 0, title.n)
  put_bytes(opf, b"</dc:title><dc:creator>"); put_xml_f(opf, author.d, 0, author.n)
  put_bytes(opf, b"</dc:creator><dc:language>ja</dc:language></metadata><manifest><item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/><item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>")
  for i = 1; i <= ch_count; i = i + 1 {
    put_bytes(opf, b"<item id=\"chapter_"); put_pad3(opf, i)
    put_bytes(opf, b"\" href=\"chapter_"); put_pad3(opf, i)
    put_bytes(opf, b".xhtml\" media-type=\"application/xhtml+xml\"/>")
  }
  put_bytes(opf, b"</manifest><spine page-progression-direction=\"rtl\"><itemref idref=\"nav\" linear=\"no\"/>")
  for i = 1; i <= ch_count; i = i + 1 {
    put_bytes(opf, b"<itemref idref=\"chapter_"); put_pad3(opf, i); put_bytes(opf, b"\"/>")
  }
  put_bytes(opf, b"</spine></package>")
  let opf_name = buf_new(24); put_bytes(opf_name, b"OEBPS/content.opf")
  zip_add(zip, cd, opf_name.d, 0, opf_name.n, opf.d, 0, opf.n); entry_count += 1

  let nav = buf_new(nav_items.n + 256)
  put_bytes(nav, b"<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE html><html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\"ja\"><head><meta charset=\"UTF-8\"/><title>")
  put_xml_f(nav, title.d, 0, title.n)
  put_bytes(nav, b"</title></head><body><nav epub:type=\"toc\"><h1>")
  put_xml_f(nav, title.d, 0, title.n)
  put_bytes(nav, b"</h1><ol>")
  put_fslice(nav, nav_items.d, 0, nav_items.n)
  put_bytes(nav, b"</ol></nav></body></html>")
  let nav_name = buf_new(20); put_bytes(nav_name, b"OEBPS/nav.xhtml")
  zip_add(zip, cd, nav_name.d, 0, nav_name.n, nav.d, 0, nav.n); entry_count += 1

  // Append Central Directory + EOCD
  let cd_start = zip.n
  put_fslice(zip, cd.d, 0, cd.n)
  put_u32(zip, 0x06054B50)
  put_u32(zip, 0)
  put_u16(zip, entry_count); put_u16(zip, entry_count)
  put_u32(zip, cd.n); put_u32(zip, cd_start); put_u16(zip, 0)

  Bytes::makei(zip.n, fn(i) { zip.d[i] })
}

// ============================================================
// Minimal JS <-> Wasm-GC byte bridge (zero GC-interop complexity)
// ============================================================

let g_in : Ref[FixedArray[Byte]] = { val: FixedArray::make(0, b'\x00') }
let g_out : Ref[Bytes] = { val: Bytes::make(0, b'\x00') }

pub fn in_alloc(n : Int) -> Unit {
  g_in.val = FixedArray::make(n, b'\x00')
}

pub fn in_set(i : Int, v : Int) -> Unit {
  g_in.val[i] = v.to_byte()
}

pub fn convert_run(txt_len : Int, title_len : Int, uid_len : Int) -> Int {
  let buf = g_in.val
  let txt = Bytes::makei(txt_len, fn(i) { buf[i] })
  let title = Bytes::makei(title_len, fn(i) { buf[txt_len + i] })
  let uid = Bytes::makei(uid_len, fn(i) { buf[txt_len + title_len + i] })
  let res = convert_aozora_utf8(txt, title, uid)
  g_out.val = res
  g_in.val = FixedArray::make(0, b'\x00')
  res.length()
}

pub fn out_get(i : Int) -> Int {
  g_out.val[i].to_int()
}

// ============================================================
// XTC 1-bit Page Dithering (O(N) 256-bin histogram autocontrast +
// 1.3x contrast + Floyd-Steinberg + MSB-first XTG bit-packing)
// Input in g_in: w * h * 4 RGBA bytes. Output in g_out: ((w+7)/8) * h bytes.
// ============================================================

pub fn xtc_dither_run(w : Int, h : Int) -> Int {
  let n = w * h
  if n <= 0 || g_in.val.length() < n * 4 {
    g_out.val = Bytes::make(0, b'\x00')
    return 0
  }
  let src = g_in.val
  // 256-bin histogram (packed as 4-byte LE ints in FixedArray[Byte] to avoid Array[Int] monomorphization)
  let hist = FixedArray::make(256 * 4, b'\x00')
  let gray = FixedArray::make(n * 2, b'\x00') // signed 16-bit fixed-point (value * 16)
  for i = 0; i < n; i = i + 1 {
    let p = i * 4
    let luma = (src[p].to_int() * 77 + src[p + 1].to_int() * 150 + src[p + 2].to_int() * 29) >> 8
    let hp = luma * 4
    let cnt = get_i32(hist, hp) + 1
    hist[hp] = (cnt & 0xFF).to_byte()
    hist[hp + 1] = ((cnt >> 8) & 0xFF).to_byte()
    hist[hp + 2] = ((cnt >> 16) & 0xFF).to_byte()
    hist[hp + 3] = ((cnt >> 24) & 0xFF).to_byte()
    gray[i * 2] = luma.to_byte()
  }

  // 1% cutoff lo / hi from histogram (O(256) instead of O(N log N) sort!)
  let cut = n / 100
  let mut lo = 0
  let mut acc = 0
  for b = 0; b < 256; b = b + 1 {
    acc += get_i32(hist, b * 4)
    if acc > cut { lo = b; break }
  }
  let mut hi = 255
  acc = 0
  for b = 255; b >= 0; b = b - 1 {
    acc += get_i32(hist, b * 4)
    if acc > cut { hi = b; break }
  }
  let span = if hi > lo { hi - lo } else { 1 }

  // Apply autocontrast + 1.3x contrast around 128, store as signed 16-bit (val * 16)
  for i = 0; i < n; i = i + 1 {
    let mut v = gray[i * 2].to_int()
    if hi > lo {
      v = ((v - lo) * 255) / span
      if v < 0 { v = 0 } else if v > 255 { v = 255 }
    }
    v = ((v - 128) * 13) / 10 + 128
    if v < 0 { v = 0 } else if v > 255 { v = 255 }
    let fp = v * 16
    gray[i * 2] = (fp & 0xFF).to_byte()
    gray[i * 2 + 1] = ((fp >> 8) & 0xFF).to_byte()
  }

  // Floyd-Steinberg dithering + direct MSB-first XTG 1-bit packing
  let bpr = (w + 7) >> 3
  let out = FixedArray::make(bpr * h, b'\x00')
  fn get_s16(a : FixedArray[Byte], idx : Int) -> Int {
    let v = a[idx * 2].to_int() | (a[idx * 2 + 1].to_int() << 8)
    if v >= 32768 { v - 65536 } else { v }
  }
  fn add_s16(a : FixedArray[Byte], idx : Int, delta : Int) -> Unit {
    let nv = get_s16(a, idx) + delta
    let u = nv & 0xFFFF
    a[idx * 2] = (u & 0xFF).to_byte()
    a[idx * 2 + 1] = ((u >> 8) & 0xFF).to_byte()
  }

  for y = 0; y < h; y = y + 1 {
    let row = y * w
    let orow = y * bpr
    for x = 0; x < w; x = x + 1 {
      let idx = row + x
      let old_fp = get_s16(gray, idx)
      let is_white = old_fp >= 2048 // 128 * 16
      if is_white {
        let bi = orow + (x >> 3)
        out[bi] = (out[bi].to_int() | (1 << (7 - (x & 7)))).to_byte()
      }
      let new_fp = if is_white { 4080 } else { 0 } // 255 * 16
      let err = (old_fp - new_fp) >> 4 // divide by 16 for FS weights
      if x + 1 < w { add_s16(gray, idx + 1, err * 7) }
      if y + 1 < h {
        let nrow = idx + w
        if x > 0 { add_s16(gray, nrow - 1, err * 3) }
        add_s16(gray, nrow, err * 5)
        if x + 1 < w { add_s16(gray, nrow + 1, err) }
      }
    }
  }
  g_in.val = FixedArray::make(0, b'\x00')
  g_out.val = Bytes::makei(bpr * h, fn(i) { out[i] })
  bpr * h
}

// ============================================================
// EPUB SVG Cover & SVG-Wrapped Image Unwrapper (UTF-8 streaming)
// ============================================================

fn find_href_val(b : Bytes, lo : Int, hi : Int) -> Int {
  // Returns start of href value (g_rest.val = end), or -1
  let mut p = find_b(b, lo, hi, b"xlink:href=")
  let mut key_len = 11
  if p < 0 {
    p = find_b(b, lo, hi, b"href=")
    key_len = 5
  }
  if p < 0 { return -1 }
  let qpos = p + key_len
  if qpos >= hi { return -1 }
  let q = b[qpos]
  if q != b'"' && q != b'\'' { return -1 }
  let mut end = qpos + 1
  while end < hi && b[end] != q { end += 1 }
  if end >= hi || end == qpos + 1 { return -1 }
  g_rest.val = end
  qpos + 1
}

// Returns output length (>0 if fixed), or 0 if unchanged.
pub fn fix_svg_cover_run(len : Int) -> Int {
  let b = Bytes::makei(len, fn(i) { g_in.val[i] })
  let has_svg = find_b(b, 0, len, b"<svg") >= 0
  if !has_svg || find_b(b, 0, len, b"xlink:href") < 0 { return 0 }
  let is_cov = find_b(b, 0, len, b"calibre:cover") >= 0 ||
               find_b(b, 0, len, b"name=\"cover\"") >= 0 ||
               find_b(b, 0, len, b"<title>Cover</title>") >= 0
  if !is_cov { return 0 }
  let hlo = find_href_val(b, 0, len)
  if hlo < 0 { return 0 }
  let hhi = g_rest.val
  let out = buf_new(320 + (hhi - hlo))
  put_bytes(out, b"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"en\" xml:lang=\"en\">\n<head><meta content=\"text/html; charset=UTF-8\" http-equiv=\"default-style\"/><title>Cover</title></head>\n<body><section epub:type=\"cover\"><img style=\"max-width:100%;height:auto\" alt=\"Cover\" src=\"")
  put_slice(out, b, hlo, hhi)
  put_bytes(out, b"\"/></section></body>\n</html>")
  g_out.val = Bytes::makei(out.n, fn(i) { out.d[i] })
  out.n
}

// Replaces <svg...>...<image ...xlink:href="..."/>...</svg> with <img .../>
// Returns output length (>0 if >=1 fixed), or 0 if unchanged.
pub fn fix_svg_images_run(len : Int) -> Int {
  let b = Bytes::makei(len, fn(i) { g_in.val[i] })
  if find_b(b, 0, len, b"<svg") < 0 || find_b(b, 0, len, b"xlink:href") < 0 { return 0 }
  let out = buf_new(len)
  let mut pos = 0
  let mut fixed = 0
  while pos < len {
    let s = find_b(b, pos, len, b"<svg")
    if s < 0 {
      put_slice(out, b, pos, len)
      break
    }
    let e1 = find_b(b, s, len, b"</svg>")
    let e2 = find_b(b, s, len, b"</svg:svg>")
    let mut e = -1
    let mut elen = 0
    if e1 >= 0 && (e2 < 0 || e1 < e2) { e = e1; elen = 6 }
    else if e2 >= 0 { e = e2; elen = 10 }
    if e < 0 {
      put_slice(out, b, pos, len)
      break
    }
    let img_pos = find_b(b, s, e, b"image")
    let hlo = if img_pos >= 0 { find_href_val(b, img_pos, e) } else { -1 }
    if hlo >= 0 {
      let hhi = g_rest.val
      put_slice(out, b, pos, s)
      put_bytes(out, b"<img style=\"max-width:100%;height:auto\" src=\"")
      put_slice(out, b, hlo, hhi)
      put_bytes(out, b"\" alt=\"\" />")
      fixed += 1
      pos = e + elen
    } else {
      put_slice(out, b, pos, e + elen)
      pos = e + elen
    }
  }
  if fixed == 0 { return 0 }
  g_out.val = Bytes::makei(out.n, fn(i) { out.d[i] })
  out.n
}
