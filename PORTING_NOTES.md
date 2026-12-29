# Porting notes: upstream 2.1.0 TXT/Markdown + EPUB reuse

Branch: `feat/epub-md-210-port`. Upstream `crosspoint-reader` 2.1.0.

## What landed

- `lib/Txt/TxtToHtml.{h,cpp}` — TXT and Markdown to XHTML, adapted (not
  literal) from upstream. Invalid UTF-8 is repaired to U+FFFD (one per bad
  byte), cache tags `<!-- TXT_CACHE_VERSION: 2 -->` / `<!-- MD_CACHE_VERSION: 2 -->`.
  Markdown subset: headings, fenced code, inline code, bold/italic,
  lists, blockquotes, links/images (text only). Japanese UTF-8 passes
  through verbatim; `_` emphasis only at word boundaries (`snake_case` safe).
- `test/run_txt_to_html_test.sh` + `test/txt_to_html/TxtToHtmlTest.cpp` —
  75 host checks, all passing.
- EPUB archive reuse: `Epub::load()` keeps one `ZipFile` open across the
  OPF and TOC passes (and CSS passes), instead of a fresh `ZipFile` per
  item. TOC NCX/nav now stream directly from the archive instead of a
  temp-file round-trip. `ZipFile::restartMemberSearch()` added.
  All Japanese features (vertical, ruby, kinsoku, Aozora) untouched.

## Follow-up wiring (not done — needs firmware build to verify)

1. `ReaderActivity.cpp` / TXT reader: convert `.txt` and `.md` files with
   `TxtToHtml::stream()` (8 KB reader chunks, write to cache XHTML) when
   the file is not already converted; key the cache on the version tags
   above. `.md` files must be detected via `FsHelpers::hasMarkdownExtension`
   alongside `hasTxtExtension`.
2. Markdown renderers (if any) should reuse the same XHTML cache path so
   vertical/kinsoku processing applies unchanged.
3. Rebuild firmware and spot-check a Japanese Rust Book `.md` (headings,
   fenced code, lists) plus a plain Japanese `.txt` (leading-space
   `&#160;` handling) on device.

## Verification

- `bash test/run_txt_to_html_test.sh` — 75/75.
- `verify_metrics` (no args) — target 100/100, `.pi/verifier.json` untouched.
- No PlatformIO in this container: host `c++ -std=c++20` only; firmware
  build deferred to CI.
