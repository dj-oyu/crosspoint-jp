#!/usr/bin/env python3
"""Unit tests for scripts/build_html.py JS/CSS minification."""
import gzip
import importlib.util
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("build_html", ROOT / "scripts" / "build_html.py")
build_html = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build_html)
minify_js = build_html.minify_js
minify_css = build_html.minify_css
minify_html = build_html.minify_html


def _node_check(source):
    if not shutil.which("node"):
        return None
    with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False, encoding="utf-8") as fh:
        fh.write(source)
        path = fh.name
    try:
        return subprocess.run(["node", "--check", path], capture_output=True, text=True)
    finally:
        os.unlink(path)


class TestMinifyJs(unittest.TestCase):
    def test_string_urls_preserved(self):
        src = "const a = 'ws://host/ws';\nconst b = \"http://a/b\";\nconst c = 'https://x/y?z=1';"
        out = minify_js(src)
        self.assertIn("'ws://host/ws'", out)
        self.assertIn('"http://a/b"', out)
        self.assertIn("'https://x/y?z=1'", out)
        self.assertIsNotNone(_node_check(out))

    def test_regex_preserved(self):
        out = minify_js("const r = /foo/bar/g; // comment\nconst s = /a\\/b|c/g;")
        self.assertIn("/foo/bar/g", out)
        self.assertIn(r"/a\/b|c/g", out)
        self.assertIsNotNone(_node_check(out))

    def test_template_literals(self):
        src = "const t = `ws://${host}/ws // not a comment`;\nconst u = `a ${x + 1} b`;"
        out = minify_js(src)
        self.assertIn("ws://${host}/ws // not a comment", out)
        self.assertIsNotNone(_node_check(out))

    def test_comment_stripping(self):
        out = minify_js("const a = 1; // trailing\n/* block\n comment */ const b = 2;")
        self.assertNotIn("// trailing", out)
        self.assertNotIn("block", out)
        self.assertIn("const a=1;", out)
        self.assertIn("const b=2;", out)

    def test_comments_inside_strings_kept(self):
        out = minify_js("const s = '/* not a comment */'; const t = \"// also kept\";")
        self.assertIn("'/* not a comment */'", out)
        self.assertIn('"// also kept"', out)

    def test_division_not_regex(self):
        out = minify_js("const x = a / b / c;")
        self.assertIn("a/b/c", out)
        self.assertIsNotNone(_node_check(out))

    def test_regex_after_keyword(self):
        out = minify_js("if (x) return /foo/.test(y);")
        self.assertIn("/foo/", out)

    def test_blank_lines_collapsed_and_asi_preserved(self):
        out = minify_js("const a = 1\n\n\n\nconst b = 2")
        self.assertNotIn("\n\n", out)
        self.assertIn("\n", out)  # newline kept for ASI safety


class TestMinifyCss(unittest.TestCase):
    def test_css_comments_and_whitespace(self):
        out = minify_css("a { color: red; /* hi */ margin: 0; }")
        self.assertEqual(out, "a{color:red;margin:0}")
        self.assertNotIn("/* hi */", out)

    def test_css_strings_preserved(self):
        out = minify_css('a::before { content: "x: y; { z }"; }')
        self.assertIn('"x: y; { z }"', out)


class TestHtmlAndGzip(unittest.TestCase):
    def test_minify_html_minifies_script_and_style(self):
        src = ("<html><style>/* c */ body { color: red; }</style>"
               "<script>const a = 1; // hi\nconst b = 2;</script>"
               "<pre>  keep  me  </pre></html>")
        out = minify_html(src)
        self.assertNotIn("/* c */", out)
        self.assertNotIn("// hi", out)
        self.assertIn("keep  me", out)

    def test_all_html_and_js_files(self):
        html_files = sorted((ROOT / "src" / "network" / "html").glob("*.html"))
        js_files = sorted((ROOT / "src" / "network" / "html" / "js").glob("*.js"))
        self.assertTrue(html_files)
        self.assertTrue(js_files)
        before = 0
        after = 0
        for path in html_files:
            src = path.read_text(encoding="utf-8")
            out = minify_html(src)
            before += len(gzip.compress(src.encode("utf-8"), compresslevel=9))
            after += len(gzip.compress(out.encode("utf-8"), compresslevel=9))
            for script in re.findall(r"<script[^>]*>(.*?)</script>", out, re.S | re.I):
                result = _node_check(script)
                if result is not None:
                    self.assertEqual(result.returncode, 0, f"{path}: {result.stderr}")
        for path in js_files:
            src = path.read_text(encoding="utf-8")
            out = minify_js(src)
            before += len(gzip.compress(src.encode("utf-8"), compresslevel=9))
            after += len(gzip.compress(out.encode("utf-8"), compresslevel=9))
            result = _node_check(out)
            if result is not None:
                self.assertEqual(result.returncode, 0, f"{path}: {result.stderr}")
        print(f"\ngzipped before={before} after={after} saved={before - after}")
        self.assertGreaterEqual(before - after, 15 * 1024,
                                "expected >= 15 KB gzipped saving from minification")


if __name__ == "__main__":
    unittest.main(verbosity=2)
