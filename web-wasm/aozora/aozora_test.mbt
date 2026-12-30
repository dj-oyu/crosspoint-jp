test "aozora wasm bridge roundtrip" {
  let sample : Bytes = b"\xE5\x90\xBE\xE8\xBC\xA9\xE3\x81\xAF\xE7\x8C\xAB\xE3\x81\xA7\xE3\x81\x82\xE3\x82\x8B\n\xE5\xA4\x8F\xE7\x9B\xAE\xE6\xBC\xB1\xE7\x9F\xB3\n\n-------\n\xE3\x80\x90\xE3\x83\x86\xE3\x82\xAD\xE3\x82\xB9\xE3\x83\x88\xE4\xB8\xAD\xE3\x81\xAB\xE7\x8F\xBE\xE3\x82\x8C\xE3\x82\x8B\xE8\xA8\x98\xE5\x8F\xB7\xE3\x81\xAB\xE3\x81\xA4\xE3\x81\x84\xE3\x81\xA6\xE3\x80\x91\n-------\n\n\xE5\x90\xBE\xE8\xBC\xA9\xE3\x80\x8A\xE3\x82\x8F\xE3\x81\x8C\xE3\x81\xAF\xE3\x81\x84\xE3\x80\x8B\xE3\x81\xAF\xE7\x8C\xAB\xE3\x81\xA7\xE3\x81\x82\xE3\x82\x8B\xE3\x80\x82\n"
  let title : Bytes = b"neko"
  let uid : Bytes = b"urn:uuid:1234"
  let total = sample.length() + title.length() + uid.length()
  in_alloc(total)
  for i = 0; i < sample.length(); i = i + 1 { in_set(i, sample[i].to_int()) }
  for i = 0; i < title.length(); i = i + 1 { in_set(sample.length() + i, title[i].to_int()) }
  for i = 0; i < uid.length(); i = i + 1 { in_set(sample.length() + title.length() + i, uid[i].to_int()) }
  let out_len = convert_run(sample.length(), title.length(), uid.length())
  assert_true(out_len > 200)
  assert_eq(out_get(0), 0x50)
  assert_eq(out_get(1), 0x4B)
  assert_eq(out_get(2), 0x03)
  assert_eq(out_get(3), 0x04)
}

test "xtc dither 8x2" {
  // 8x2 image: top row white (255), bottom row black (0)
  let w = 8
  let h = 2
  in_alloc(w * h * 4)
  for y = 0; y < h; y = y + 1 {
    let v = if y == 0 { 255 } else { 0 }
    for x = 0; x < w; x = x + 1 {
      let p = (y * w + x) * 4
      in_set(p, v); in_set(p + 1, v); in_set(p + 2, v); in_set(p + 3, 255)
    }
  }
  let n = xtc_dither_run(w, h)
  assert_eq(n, 2)
  assert_eq(out_get(0), 0xFF)
  assert_eq(out_get(1), 0x00)
}

test "fix svg cover and images" {
  let cov : Bytes = b"<html><head><title>Cover</title></head><body><svg><image xlink:href=\"cover.jpg\"/></svg></body></html>"
  in_alloc(cov.length())
  for i = 0; i < cov.length(); i = i + 1 { in_set(i, cov[i].to_int()) }
  let n1 = fix_svg_cover_run(cov.length())
  assert_true(n1 > 100)

  let img : Bytes = b"<body><svg viewBox=\"0 0 100 100\"><image xlink:href=\"img1.jpg\"/></svg></body>"
  in_alloc(img.length())
  for i = 0; i < img.length(); i = i + 1 { in_set(i, img[i].to_int()) }
  let n2 = fix_svg_images_run(img.length())
  assert_true(n2 > 20)
}
