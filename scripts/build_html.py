import os
import re
import gzip
import shutil
import subprocess

SRC_DIR = "src"

_ESBUILD_CMD = None


def _get_esbuild_cmd():
    global _ESBUILD_CMD
    if _ESBUILD_CMD is not None:
        return _ESBUILD_CMD
    exe = shutil.which("esbuild")
    if exe:
        _ESBUILD_CMD = [exe]
        return _ESBUILD_CMD
    npx = shutil.which("npx") or shutil.which("npx.cmd")
    if npx:
        try:
            r = subprocess.run([npx, "--no-install", "esbuild", "--version"],
                               capture_output=True, timeout=5)
            if r.returncode == 0:
                _ESBUILD_CMD = [npx, "--no-install", "esbuild"]
                return _ESBUILD_CMD
        except Exception:
            pass
    _ESBUILD_CMD = []
    return _ESBUILD_CMD


def _esbuild_minify(code: str, loader: str):
    cmd = _get_esbuild_cmd()
    if not cmd:
        return None
    try:
        r = subprocess.run(
            cmd + [f"--loader={loader}", "--minify"],
            input=code.encode("utf-8"),
            capture_output=True,
            timeout=15,
        )
        if r.returncode == 0 and r.stdout:
            return r.stdout.decode("utf-8")
    except Exception:
        pass
    return None

_REGEX_KEYWORDS = frozenset({
    "return", "typeof", "case", "delete", "void", "in", "of", "instanceof",
    "new", "throw", "else", "do", "yield", "await",
})


def _is_word_char(ch):
    return ch.isalnum() or ch in "_$"


def _scan_string(text, i):
    """Return index just past the string starting at i (text[i] is a quote)."""
    quote = text[i]
    i += 1
    n = len(text)
    while i < n:
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote:
            return i + 1
        if c == "\n" and quote != "`":
            return i  # unterminated; let caller handle
        i += 1
    return i


def _scan_regex(text, i):
    """Return index just past the regex starting at i (text[i] == '/')."""
    n = len(text)
    i += 1
    in_class = False
    while i < n:
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == "[":
            in_class = True
        elif c == "]":
            in_class = False
        elif c == "/" and not in_class:
            i += 1
            while i < n and _is_word_char(text[i]):
                i += 1  # flags
            return i
        elif c == "\n":
            return i  # unterminated; bail out
        i += 1
    return i


def _extract_balanced(text, i):
    """Extract contents of a ${ ... } interpolation.

    ``i`` is just past ``${``. Returns (inner_text, index_past_matching_brace).
    """
    n = len(text)
    depth = 1
    start = i
    while i < n and depth > 0:
        c = text[i]
        if c in "\"'":
            i = _scan_string(text, i)
        elif c == "`":
            _, i = _scan_template(text, i)
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            end = text.find("*/", i + 2)
            i = n if end == -1 else end + 2
        elif c == "{":
            depth += 1
            i += 1
        elif c == "}":
            depth -= 1
            i += 1
        else:
            i += 1
    return text[start:i - 1 if depth == 0 else i], i


def _scan_template(text, i):
    """Return (minified_template_text, index just past the closing backtick)."""
    n = len(text)
    out = ["`"]
    i += 1
    while i < n:
        c = text[i]
        if c == "\\":
            out.append(text[i:i + 2])
            i += 2
            continue
        if c == "`":
            out.append("`")
            return "".join(out), i + 1
        if c == "$" and i + 1 < n and text[i + 1] == "{":
            inner, i = _extract_balanced(text, i + 2)
            out.append("${" + minify_js(inner) + "}")
            continue
        out.append(c)
        i += 1
    return "".join(out), i


def minify_js(source: str) -> str:
    """Minify JavaScript without corrupting strings, templates, or regexes.

    Strips comments, trims per-line whitespace and collapses blank lines.
    A single newline is preserved wherever the source had one so that
    semicolon-less (ASI-dependent) code keeps its meaning. Whitespace
    between other tokens is dropped unless two word characters would merge.
    """
    out = []
    i = 0
    n = len(source)
    pending_space = False
    pending_newline = False
    last_word = ""
    prev_is_value = False  # last significant token can be followed by a divisor

    def emit(chunk, is_value):
        nonlocal pending_space, pending_newline, last_word, prev_is_value
        if pending_newline and out and out[-1] != "\n":
            out.append("\n")
        elif pending_space and out and _is_word_char(out[-1][-1]) and chunk and _is_word_char(chunk[0]):
            out.append(" ")
        out.append(chunk)
        pending_space = False
        pending_newline = False
        last_word = ""
        prev_is_value = is_value

    while i < n:
        c = source[i]
        if c in " \t\r":
            pending_space = True
            i += 1
            continue
        if c == "\n":
            pending_newline = True
            pending_space = False
            i += 1
            continue
        if c == "/" and i + 1 < n and source[i + 1] == "/":
            end = source.find("\n", i)
            i = n if end == -1 else end
            continue
        if c == "/" and i + 1 < n and source[i + 1] == "*":
            end = source.find("*/", i + 2)
            i = n if end == -1 else end + 2
            if "\n" in source[i - 2:]:  # keep ASI safety across multi-line comments
                pending_newline = True
            continue
        if c in "\"'":
            end = _scan_string(source, i)
            emit(source[i:end], True)
            i = end
            continue
        if c == "`":
            chunk, i = _scan_template(source, i)
            emit(chunk, True)
            continue
        if c == "/" and not prev_is_value:
            end = _scan_regex(source, i)
            emit(source[i:end], True)
            i = end
            continue
        if _is_word_char(c):
            j = i + 1
            while j < n and _is_word_char(source[j]):
                j += 1
            word = source[i:j]
            emit(word, word not in _REGEX_KEYWORDS)
            i = j
            continue
        # Punctuation / operator.
        if last_word:
            # Word ended at a non-word char; handled by emit below resetting.
            pass
        emit(c, c in ")]}")
        i += 1

    return "".join(out).strip()


def minify_css(source: str) -> str:
    """Minify CSS: strip /* */ comments and collapse whitespace around
    ``{``, ``}``, ``:``, ``;`` and ``,`` (strings are preserved verbatim)."""
    out = []
    i = 0
    n = len(source)
    pending_space = False
    while i < n:
        c = source[i]
        if c in "\"'":
            end = _scan_string(source, i)
            if pending_space and out and not out[-1].endswith((" ", "{", "}", ":", ";", ",")):
                out.append(" ")
            pending_space = False
            out.append(source[i:end])
            i = end
            continue
        if c == "/" and i + 1 < n and source[i + 1] == "*":
            end = source.find("*/", i + 2)
            i = n if end == -1 else end + 2
            pending_space = True
            continue
        if c.isspace():
            pending_space = True
            i += 1
            continue
        if c == ";" and i + 1 < n and source[i + 1:i + 2].strip() == "}" or (
            c == ";" and source[i + 1:].lstrip()[:1] == "}"
        ):
            pending_space = False
            i += 1
            continue
        if c in "{}:;,":
            pending_space = False
            out.append(c)
            i += 1
            continue
        if pending_space and out and not out[-1].endswith((" ", "{", "}", ":", ";", ",")):
            out.append(" ")
        pending_space = False
        out.append(c)
        i += 1
    return "".join(out).strip()


def minify_html(html: str) -> str:
    preserve_tags = ['pre', 'code', 'textarea']
    preserve_regex = '|'.join(preserve_tags)
    preserve_blocks = []

    def preserve(match):
        preserve_blocks.append(match.group(0))
        return f"__PRESERVE_BLOCK_{len(preserve_blocks)-1}__"

    html = re.sub(rf'<({preserve_regex})[\s\S]*?</\1>', preserve, html, flags=re.IGNORECASE)

    # Minify <script> and <style> bodies (skip external scripts).
    def process_script_style(match):
        tag = match.group(1).lower()
        attrs = match.group(2) or ""
        body = match.group(3)
        if tag == "script":
            if re.search(r'\bsrc\s*=', attrs, flags=re.IGNORECASE):
                return match.group(0)
            return f"<{match.group(1)}{attrs}>{minify_js(body)}</{match.group(1)}>"
        if tag == "style":
            return f"<{match.group(1)}{attrs}>{minify_css(body)}</{match.group(1)}>"
        return match.group(0)

    html = re.sub(
        r'<(script|style)(\s[^>]*)?>([\s\S]*?)</\1>',
        process_script_style,
        html,
        flags=re.IGNORECASE,
    )

    # Re-protect the (now minified) script/style blocks so the generic
    # whitespace collapsing below does not touch them.
    def protect(match):
        preserve_blocks.append(match.group(0))
        return f"__PRESERVE_BLOCK_{len(preserve_blocks)-1}__"

    html = re.sub(r'<(script|style)[\s\S]*?</\1>', protect, html, flags=re.IGNORECASE)

    # Remove HTML comments
    html = re.sub(r'<!--.*?-->', '', html, flags=re.DOTALL)

    # Collapse all whitespace between tags
    html = re.sub(r'>\s+<', '><', html)

    # Collapse multiple spaces inside tags
    html = re.sub(r'\s+', ' ', html)

    # Restore preserved blocks
    for i, block in enumerate(preserve_blocks):
        html = html.replace(f"__PRESERVE_BLOCK_{i}__", block)

    return html.strip()


def sanitize_identifier(name: str) -> str:
    """Sanitize a filename to create a valid C identifier.

    C identifiers must:
    - Start with a letter or underscore
    - Contain only letters, digits, and underscores
    """
    # Replace non-alphanumeric characters (including hyphens) with underscores
    sanitized = re.sub(r'[^a-zA-Z0-9_]', '_', name)
    # Prefix with underscore if starts with a digit
    if sanitized and sanitized[0].isdigit():
        sanitized = f"_{sanitized}"
    return sanitized


def main():
    for root, _, files in os.walk(SRC_DIR):
        for file in files:
            if file.endswith((".html", ".js", ".css", ".wasm")):
                file_path = os.path.join(root, file)
                if file.endswith(".wasm"):
                    with open(file_path, "rb") as f:
                        raw_bytes = f.read()
                    orig_len = len(raw_bytes)
                    proc_len = orig_len
                    compressed = gzip.compress(raw_bytes, compresslevel=9)
                    suffix = "Wasm"
                else:
                    with open(file_path, "r", encoding="utf-8") as f:
                        content = f.read()

                    if file.endswith(".html"):
                        processed = minify_html(content)
                        suffix = "Html"
                    elif file.endswith(".css"):
                        processed = _esbuild_minify(content, "css") or minify_css(content)
                        suffix = "Css"
                    else:
                        processed = _esbuild_minify(content, "js") or minify_js(content)
                        suffix = "Js"

                    orig_len = len(content)
                    proc_len = len(processed)
                    # Compress with gzip (compresslevel 9 is maximum compression)
                    # IMPORTANT: we don't use brotli because Firefox doesn't support brotli with insecured context (only supported on HTTPS)
                    compressed = gzip.compress(processed.encode('utf-8'), compresslevel=9)

                # Create valid C identifier from filename
                base_name = sanitize_identifier(f"{os.path.splitext(file)[0]}{suffix}")
                header_path = os.path.join(root, f"{base_name}.generated.h")

                with open(header_path, "w", encoding="utf-8") as h:
                    h.write(f"// THIS FILE IS AUTOGENERATED, DO NOT EDIT MANUALLY\n\n")
                    h.write(f"#pragma once\n")
                    h.write(f"#include <cstddef>\n\n")

                    # Write the compressed data as a byte array
                    h.write(f"constexpr char {base_name}[] PROGMEM = {{\n")

                    # Write bytes in rows of 16
                    for i in range(0, len(compressed), 16):
                        chunk = compressed[i:i+16]
                        hex_values = ', '.join(f'0x{b:02x}' for b in chunk)
                        h.write(f"  {hex_values},\n")

                    h.write(f"}};\n\n")
                    h.write(f"constexpr size_t {base_name}CompressedSize = {len(compressed)};\n")
                    h.write(f"constexpr size_t {base_name}OriginalSize = {proc_len};\n")

                print(f"Generated: {header_path}")
                print(f"  Original: {orig_len} bytes")
                print(f"  Minified: {proc_len} bytes ({100*proc_len/orig_len:.1f}%)")
                print(f"  Compressed: {len(compressed)} bytes ({100*len(compressed)/orig_len:.1f}%)")


if __name__ == "__main__" or "SCons" in __name__ or "Import" in globals():
    main()
