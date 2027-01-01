#!/usr/bin/env python3
"""Build LazyCoder's installable Zed-style language/framework extensions.

Generates every extension under extensions/<id>/ from declarative specs,
compiles a real WebAssembly binary per extension (with embedded metadata),
packages GitHub-release ZIP assets in extensions/dist/, and writes the
embedded marketplace catalog at extensions/catalog.json.
"""
from __future__ import annotations

import json
import shutil
import struct
import subprocess
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = ROOT.parent
DIST = ROOT / "dist"
REPO = "SanjaiM89/lazycoder"
RELEASE_TAG = "ide-extensions-v1"
DOWNLOAD_BASE = f"https://github.com/{REPO}/releases/download/{RELEASE_TAG}"
VERSION = "1.0.0"
PUBLISHER = "LazyCoder"


def toml_value(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, str):
        escaped = (
            value.replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("\n", "\\n")
            .replace("\r", "\\r")
            .replace("\t", "\\t")
        )
        return f'"{escaped}"'
    if isinstance(value, (int, float)):
        return str(value)
    if isinstance(value, list):
        return "[" + ", ".join(toml_value(item) for item in value) + "]"
    if isinstance(value, dict):
        return "{ " + ", ".join(f"{k} = {toml_value(v)}" for k, v in value.items()) + " }"
    raise TypeError(type(value))


def lang(name, grammar, suffixes, keywords, **extra):
    cfg = {
        "name": name,
        "grammar": grammar,
        "path_suffixes": suffixes,
        "keywords": keywords,
        "tab_size": extra.pop("tab_size", 4),
        "hard_tabs": extra.pop("hard_tabs", False),
    }
    for key in ("file_names", "shebang_patterns", "line_comments", "indent_after"):
        if key in extra:
            cfg[key] = extra.pop(key)
    if "block_comment" in extra:
        cfg["block_comment"] = extra.pop("block_comment")
    if "brackets" in extra:
        cfg["brackets"] = extra.pop("brackets")
    for key in ("lsp_language_id", "formatter", "run", "build", "debugger"):
        if key in extra:
            cfg[key] = extra.pop(key)
    if extra:
        cfg.update(extra)
    return cfg


def tool(program, args):
    return {"program": program, "args": args}


def render_language_config(cfg):
    lines = []
    for key in (
        "name",
        "grammar",
        "path_suffixes",
        "file_names",
        "shebang_patterns",
        "lsp_language_id",
        "line_comments",
        "block_comment",
        "tab_size",
        "hard_tabs",
        "brackets",
        "indent_after",
        "keywords",
    ):
        if key in cfg:
            lines.append(f"{key} = {toml_value(cfg[key])}")
    for key in ("formatter", "run", "build", "debugger"):
        if key in cfg and cfg[key].get("program"):
            lines.append("")
            lines.append(f"[{key}]")
            lines.append(f'program = {toml_value(cfg[key]["program"])}')
            lines.append(f'args = {toml_value(cfg[key].get("args", []))}')
    return "\n".join(lines).strip() + "\n"


def render_manifest(ext):
    lines = [
        "schema_version = 1",
        f'id = {toml_value(ext["id"])}',
        f'name = {toml_value(ext["name"])}',
        f'version = {toml_value(ext["version"])}',
        f'description = {toml_value(ext["description"])}',
        f'publisher = {toml_value(ext.get("publisher", PUBLISHER))}',
        f'authors = {toml_value(ext.get("authors", ["LazyCoder"]))}',
        f'repository = {toml_value(ext.get("repository", f"https://github.com/{REPO}"))}',
        f'features = {toml_value(ext.get("features", []))}',
    ]
    if ext.get("languages"):
        lines.append(f'languages = {toml_value(["languages/" + p for p in ext["languages"].keys()])}')
    if ext.get("snippets"):
        lines.append(f'snippets = {toml_value(["snippets/" + name + ".json" for name in ext["snippets"].keys()])}')
    for grammar_name, repo in ext.get("grammars", {}).items():
        lines += ["", f"[grammars.{grammar_name}]", f'repository = {toml_value(repo)}', 'rev = "main"']
    for server_key, server in ext.get("servers", {}).items():
        lines += [
            "",
            f"[language_servers.{server_key}]",
            f'command = {toml_value(server["command"])}',
            f'args = {toml_value(server.get("args", []))}',
        ]
        if server.get("language"):
            lines.append(f'language = {toml_value(server["language"])}')
        if server.get("languages"):
            lines.append(f'languages = {toml_value(server["languages"])}')
        if server.get("name"):
            lines.append(f'name = {toml_value(server["name"])}')
    return "\n".join(lines).strip() + "\n"


def uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            byte |= 0x80
        out.append(byte)
        if not value:
            return bytes(out)


def append_metadata(wasm_path: Path, metadata: dict):
    data = wasm_path.read_bytes()
    if b"lazycoder.metadata" in data:
        return
    name = b"lazycoder.metadata"
    payload = uleb(len(name)) + name + json.dumps(metadata, separators=(",", ":")).encode()
    wasm_path.write_bytes(data + b"\x00" + uleb(len(payload)) + payload)


def build_wasm(ext, out_dir: Path):
    src_dir = out_dir / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    c_source = src_dir / "extension.c"
    c_source.write_text(
        "/* LazyCoder Zed-style binary extension entry points.\n"
        " * Declarative language, snippet, tool and language-server metadata is\n"
        " * carried in extension.toml and the lazycoder.metadata WASM section. */\n"
        '__attribute__((export_name("lazycoder_extension_init")))\n'
        "int lazycoder_extension_init(void) { return 1; }\n\n"
        '__attribute__((export_name("lazycoder_extension_api")))\n'
        "int lazycoder_extension_api(void) { return 1; }\n"
    )
    wasm_path = out_dir / "extension.wasm"
    compiled = False
    clang = shutil.which("clang")
    if clang:
        result = subprocess.run(
            [
                clang,
                "--target=wasm32",
                "-O2",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export-dynamic",
                "-o",
                str(wasm_path),
                str(c_source),
            ],
            capture_output=True,
            text=True,
        )
        compiled = result.returncode == 0 and wasm_path.exists()
    if not compiled:
        # Valid core WebAssembly module: magic + version 1, no sections yet;
        # metadata section is appended below.
        wasm_path.write_bytes(b"\x00asm" + struct.pack("<I", 1))
    metadata = {
        "id": ext["id"],
        "name": ext["name"],
        "version": ext["version"],
        "features": ext.get("features", []),
        "languages": list(ext.get("languages", {}).keys()),
        "language_servers": {
            key: {
                "command": server["command"],
                "args": server.get("args", []),
                "language": server.get("language", ""),
            }
            for key, server in ext.get("servers", {}).items()
        },
    }
    append_metadata(wasm_path, metadata)


def readme(ext):
    lines = [
        f"# {ext['name']}",
        "",
        ext["description"],
        "",
        "## Features",
        "",
    ]
    for feature in ext.get("features", []):
        lines.append(f"- {feature}")
    lines += ["", "## Languages", ""]
    for key, cfg in ext.get("languages", {}).items():
        lines.append(f"- **{cfg['name']}** (`{key}`) — `{', '.join('.' + s for s in cfg.get('path_suffixes', []))}`")
    if ext.get("snippets"):
        lines += ["", "## Snippets", ""]
        for key in ext["snippets"]:
            lines.append(f"- `{key}.json`")
    if ext.get("servers"):
        lines += ["", "## Language servers", ""]
        for key, server in ext["servers"].items():
            args = " ".join(server.get("args", []))
            lines.append(f"- **{server.get('name', key)}** — `{server['command']} {args}`".rstrip())
    if ext.get("tools"):
        lines += ["", "## Formatter, run & build tools", ""]
        for tool_name in ext["tools"]:
            lines.append(f"- {tool_name}")
    if ext.get("sources"):
        lines += ["", "## Sources & inspiration", ""]
        for source in ext["sources"]:
            lines.append(f"- {source}")
    lines += [
        "",
        "## Install",
        "",
        "Open the Extensions panel in LazyCoder IDE (Ctrl+Shift+X), find this extension in the",
        "Marketplace, and click Install. LazyCoder downloads the release package from GitHub",
        "Releases and installs it on demand; extensions are not installed by default.",
        "",
    ]
    return "\n".join(lines)


def build_extension(ext):
    out_dir = ROOT / ext["id"]
    if out_dir.exists():
        shutil.rmtree(out_dir)
    (out_dir / "languages").mkdir(parents=True)
    for lang_key, cfg in ext.get("languages", {}).items():
        lang_dir = out_dir / "languages" / lang_key
        lang_dir.mkdir(parents=True, exist_ok=True)
        (lang_dir / "config.toml").write_text(render_language_config(cfg))
    if ext.get("snippets"):
        (out_dir / "snippets").mkdir(parents=True)
        for snippet_name, entries in ext["snippets"].items():
            (out_dir / "snippets" / f"{snippet_name}.json").write_text(
                json.dumps(entries, indent=2) + "\n"
            )
    (out_dir / "extension.toml").write_text(render_manifest(ext))
    build_wasm(ext, out_dir)
    (out_dir / "README.md").write_text(readme(ext))

    zip_path = DIST / f"{ext['id']}-{ext['version']}.zip"
    files = []
    for path in sorted(out_dir.rglob("*")):
        if path.is_file() and "src" not in path.relative_to(out_dir).parts:
            files.append(path)
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
        for path in files:
            rel = path.relative_to(out_dir).as_posix()
            info = zipfile.ZipInfo(rel, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            zf.writestr(info, path.read_bytes())
    return zip_path


C_BRACKETS = [
    {"start": "(", "end": ")"},
    {"start": "[", "end": "]"},
    {"start": "{", "end": "}"},
]
HTML_BRACKETS = [
    {"start": "(", "end": ")"},
    {"start": "[", "end": "]"},
    {"start": "{", "end": "}"},
    {"start": "<", "end": ">"},
]

PYTHON_KEYWORDS = (
    "and as assert async await break class continue def del elif else except False "
    "finally for from global if import in is lambda None nonlocal not or pass raise "
    "return True try while with yield match case"
).split()
RUST_KEYWORDS = (
    "as async await break const continue crate dyn else enum extern false fn for if impl "
    "in let loop match mod move mut pub ref return self Self static struct super trait true "
    "type unsafe use where while"
).split()
GO_KEYWORDS = (
    "break case chan const continue default defer else fallthrough for func go goto if "
    "import interface map package range return select struct switch type var"
).split()
CPP_KEYWORDS = (
    "alignas alignof and asm auto bool break case catch char class const constexpr continue "
    "decltype default delete do double else enum explicit export extern false float for friend "
    "goto if inline int long mutable namespace new noexcept nullptr operator private protected "
    "public register reinterpret_cast return short signed sizeof static static_assert "
    "static_cast struct switch template this throw true try typedef typeid typename union "
    "unsigned using virtual void volatile wchar_t while"
).split()
JAVA_KEYWORDS = (
    "abstract assert boolean break byte case catch char class const continue default do double "
    "else enum extends final finally float for goto if implements import instanceof int interface "
    "long native new package private protected public return short static strictfp super switch "
    "synchronized this throw throws transient try void volatile while record sealed permits var"
).split()
JS_KEYWORDS = (
    "async await break case catch class const continue debugger default delete do else export "
    "extends false finally for from function if import in instanceof let new null return super "
    "switch this throw true try typeof undefined var void while with yield of static get set"
).split()
TS_KEYWORDS = JS_KEYWORDS + (
    "abstract any as asserts boolean constructor declare enum implements infer interface is keyof "
    "namespace never number object private protected public readonly string symbol type unique "
    "unknown"
).split()
SHELL_KEYWORDS = "case do done elif else esac fi for function if in select then time until while export local readonly".split()
SQL_KEYWORDS = (
    "alter and as asc between by case cast check column constraint create cross current_date "
    "database delete desc distinct drop else end exists from full group having in index inner "
    "insert into is join left like limit not null offset on or order outer primary references "
    "right select set table then union unique update values view when where with"
).split()
CMAKE_KEYWORDS = (
    "and break build_command build_name case cmake_host_system_information cmake_minimum_required "
    "continue else elseif enable_language endforeach endfunction endif endmacro endwhile "
    "execute_process file find_package foreach function if include list macro message option "
    "project return set string target_link_libraries while"
).split()
RUBY_KEYWORDS = (
    "alias and begin break case class def defined do else elsif end ensure false for if in "
    "module next nil not or redo rescue retry return self super then true undef unless until when "
    "while yield"
).split()
PHP_KEYWORDS = (
    "abstract and array as break callable case catch class clone const continue declare default "
    "do else elseif enddeclare endfor endforeach endif endswitch endwhile extends final finally "
    "fn for foreach function global goto if implements include include_once instanceof insteadof "
    "interface namespace new or private protected public require require_once return static switch "
    "throw trait try use var while xor"
).split()
HTML_KEYWORDS = (
    "doctype html head body script style div span a img input button form table ul ol li section "
    "article header footer nav main template meta link title label select option textarea canvas "
    "video audio source iframe"
).split()
CSS_KEYWORDS = (
    "important media keyframes supports import font-face root from to and not only screen print "
    "hover focus active before after placeholder selection"
).split()
ANGULAR_TS_KEYWORDS = TS_KEYWORDS + (
    "Component Directive Injectable NgModule Input Output ViewChild HostListener OnInit OnDestroy "
    "signal computed effect inject resource"
).split()
ANGULAR_HTML_KEYWORDS = HTML_KEYWORDS + (
    "ngIf ngFor ngSwitch ngClass ngStyle ngModel routerLink routerLinkActive formControl formGroup "
    "ngSubmit ng-template ng-container ng-content ngNonBindable async"
).split()
DJANGO_HTML_KEYWORDS = HTML_KEYWORDS + (
    "block extends include load url csrf_token if elif else endif for endfor with endwith static "
    "trans endtrans comment endcomment autoescape endautoescape empty endifequal ifequal "
    "endwith cache endcache"
).split()
DOCKER_KEYWORDS = (
    "FROM RUN CMD LABEL MAINTAINER EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG "
    "ONBUILD STOPSIGNAL HEALTHCHECK SHELL AS"
).split()

EXTENSIONS = [
    {
        "id": "python",
        "name": "Python",
        "description": "Python language support with basedpyright/Pyright IntelliSense, Ruff formatting, snippets and runner.",
        "categories": ["Programming Languages"],
        "tags": ["python", "pyright", "basedpyright", "ruff", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["py", "pyw", "pyi"],
        "fileNames": ["SConstruct", "wscript"],
        "languages": {
            "python": lang(
                "Python", "python", ["py", "pyw", "pyi"], PYTHON_KEYWORDS,
                line_comments=["#"], tab_size=4, indent_after=[":"],
                shebang_patterns=["python", "pypy"], brackets=C_BRACKETS,
                formatter=tool("ruff", ["format", "--stdin-filename", "{file}", "-"]),
                run=tool("python", ["{file}"]),
            ),
        },
        "snippets": {
            "python": {
                "main": {"prefix": "ifmain", "body": ["if __name__ == \"__main__\":", "    main()", ""]},
                "class": {"prefix": "class", "body": ["class ${1:Name}:", "    \"\"\"${2:Docstring}.\"\"\"", "", "    def __init__(self) -> None:", "        ${3:pass}", ""]},
                "def": {"prefix": "def", "body": ["def ${1:name}(${2:args}) -> ${3:None}:", "    ${4:pass}", ""]},
                "for": {"prefix": "for", "body": ["for ${1:item} in ${2:items}:", "    ${3:pass}"]},
                "with": {"prefix": "with", "body": ["with ${1:open(path) as f}:", "    ${2:pass}"]},
                "try": {"prefix": "try", "body": ["try:", "    ${1:pass}", "except ${2:Exception} as exc:", "    ${3:pass}"]},
                "dataclass": {"prefix": "dataclass", "body": ["@dataclass", "class ${1:Name}:", "    ${2:field}: ${3:str}", ""]},
                "asyncdef": {"prefix": "async def", "body": ["async def ${1:name}(${2:args}) -> ${3:None}:", "    ${4:pass}", ""]},
            },
        },
        "servers": {
            "pyright": {"name": "basedpyright", "command": "basedpyright-langserver", "args": ["--stdio"], "language": "python"},
        },
        "tools": ["ruff format (formatter)", "python {file} (run)"],
        "features": ["Syntax highlighting", "Snippets", "Pyright / basedpyright IntelliSense", "Ruff formatting", "Python runner"],
        "sources": [
            "Zed Python language support (basedpyright, Ruff, ty, Pyrefly, PyLSP) — https://zed.dev/docs/languages/python",
            "Zed extension registry — https://github.com/zed-industries/extensions",
            "zed-extensions/ty — https://github.com/zed-extensions/ty",
        ],
    },
    {
        "id": "rust",
        "name": "Rust",
        "description": "Rust language support with rust-analyzer, rustfmt, Cargo run/build and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["rust", "rust-analyzer", "cargo", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["rs"],
        "languages": {
            "rust": lang(
                "Rust", "rust", ["rs"], RUST_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, brackets=C_BRACKETS,
                formatter=tool("rustfmt", ["--emit", "stdout"]),
                run=tool("cargo", ["run"]),
                build=tool("cargo", ["build"]),
            ),
        },
        "snippets": {
            "rust": {
                "main": {"prefix": "main", "body": ["fn main() {", "    ${1:println!(\"Hello, world!\");}", "}"]},
                "fn": {"prefix": "fn", "body": ["fn ${1:name}(${2:args}) -> ${3:()} {", "    ${4:todo!()}", "}"]},
                "struct": {"prefix": "struct", "body": ["#[derive(Debug, Clone)]", "struct ${1:Name} {", "    ${2:field}: ${3:String},", "}"]},
                "enum": {"prefix": "enum", "body": ["enum ${1:Name} {", "    ${2:Variant},", "}"]},
                "impl": {"prefix": "impl", "body": ["impl ${1:Type} {", "    ${2:fn new() -> Self { todo!() }}", "}"]},
                "trait": {"prefix": "trait", "body": ["trait ${1:Name} {", "    fn ${2:method}(&self);", "}"]},
                "test": {"prefix": "test", "body": ["#[test]", "fn ${1:name}() {", "    assert_eq!(${2:left}, ${3:right});", "}"]},
                "match": {"prefix": "match", "body": ["match ${1:value} {", "    ${2:pattern} => ${3:todo!()},", "}"]},
                "use": {"prefix": "use", "body": ["use ${1:std::collections::HashMap};"]},
            },
        },
        "servers": {
            "rust_analyzer": {"name": "rust-analyzer", "command": "rust-analyzer", "args": [], "language": "rust"},
        },
        "tools": ["rustfmt (formatter)", "cargo run (run)", "cargo build (build)"],
        "features": ["Syntax highlighting", "Snippets", "rust-analyzer IntelliSense", "rustfmt formatting", "Cargo run & build"],
        "sources": [
            "Zed Rust language support (rust-analyzer) — https://zed.dev/docs/languages/rust",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "go",
        "name": "Go",
        "description": "Go language support with gopls, gofmt, go run/build and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["go", "golang", "gopls", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["go"],
        "languages": {
            "go": lang(
                "Go", "go", ["go"], GO_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, hard_tabs=True, brackets=C_BRACKETS,
                formatter=tool("gofmt", []),
                run=tool("go", ["run", "{file}"]),
                build=tool("go", ["build", "./..."]),
            ),
        },
        "snippets": {
            "go": {
                "main": {"prefix": "main", "body": ["package main", "", "import \"fmt\"", "", "func main() {", "    fmt.Println(${1:\"Hello, world!\"})", "}"]},
                "func": {"prefix": "func", "body": ["func ${1:name}(${2:args}) ${3:error} {", "    ${4:return nil}", "}"]},
                "struct": {"prefix": "struct", "body": ["type ${1:Name} struct {", "    ${2:Field} ${3:string}", "}"]},
                "interface": {"prefix": "interface", "body": ["type ${1:Name} interface {", "    ${2:Method}(${3:args}) ${4:error}", "}"]},
                "iferr": {"prefix": "iferr", "body": ["if err != nil {", "    return ${1:err}", "}"]},
                "for": {"prefix": "for", "body": ["for ${1:i} := 0; ${1:i} < ${2:n}; ${1:i}++ {", "    ${3:}", "}"]},
                "test": {"prefix": "test", "body": ["func Test${1:Name}(t *testing.T) {", "    ${2:}", "}"]},
                "switch": {"prefix": "switch", "body": ["switch ${1:value} {", "case ${2:caseValue}:", "    ${3:}", "default:", "    ${4:}", "}"]},
            },
        },
        "servers": {
            "gopls": {"name": "gopls", "command": "gopls", "args": [], "language": "go"},
        },
        "tools": ["gofmt (formatter)", "go run {file} (run)", "go build ./... (build)"],
        "features": ["Syntax highlighting", "Snippets", "gopls IntelliSense", "gofmt formatting", "Go run & build"],
        "sources": [
            "Zed Go language support (gopls) — https://zed.dev/docs/languages/go",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "cpp",
        "name": "C/C++",
        "description": "C and C++ language support with clangd IntelliSense, clang-format, g++ runner, CMake builds and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["c", "cpp", "c++", "clangd", "cmake", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx", "ixx", "inl"],
        "languages": {
            "cpp": lang(
                "C/C++", "cpp", ["c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx", "ixx", "inl"],
                CPP_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, brackets=C_BRACKETS,
                formatter=tool("clang-format", ["--assume-filename={file}"]),
                run=tool("g++", ["-std=c++20", "-Wall", "{file}", "-o", "/tmp/lazycoder_cpp_out"]),
                build=tool("cmake", ["--build", "build"]),
            ),
        },
        "snippets": {
            "cpp": {
                "main": {"prefix": "main", "body": ["#include <iostream>", "", "int main() {", "    std::cout << \"Hello, world!\" << std::endl;", "    return 0;", "}"]},
                "include": {"prefix": "include", "body": ["#include <${1:iostream}>"]},
                "class": {"prefix": "class", "body": ["class ${1:Name} {", "public:", "    ${1:Name}();", "    ~${1:Name}();", "private:", "    ${2:};", "};"]},
                "struct": {"prefix": "struct", "body": ["struct ${1:Name} {", "    ${2:};", "};"]},
                "for": {"prefix": "for", "body": ["for (int ${1:i} = 0; ${1:i} < ${2:n}; ++${1:i}) {", "    ${3:}", "}"]},
                "vector": {"prefix": "vector", "body": ["std::vector<${1:int}> ${2:values};"]},
                "guard": {"prefix": "guard", "body": ["#pragma once", "", "${1:}"]},
                "test": {"prefix": "test", "body": ["TEST(${1:Suite}, ${2:Name}) {", "    EXPECT_EQ(${3:1}, ${4:1});", "}"]},
            },
        },
        "servers": {
            "clangd": {"name": "clangd", "command": "clangd", "args": ["--background-index"], "language": "cpp"},
        },
        "tools": ["clang-format (formatter)", "g++ -std=c++20 -Wall {file} (run)", "cmake --build build (build)"],
        "features": ["Syntax highlighting", "Snippets", "clangd IntelliSense", "clang-format formatting", "C/C++ runner (g++/clang++)", "CMake build task"],
        "sources": [
            "Zed C/C++ language support (clangd) — https://zed.dev/docs/languages/cpp",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "java",
        "name": "Java",
        "description": "Java language support with Eclipse JDT LS, google-java-format, runner and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["java", "jdtls", "language"],
        "priority": 10,
        "pathSuffixes": ["java"],
        "languages": {
            "java": lang(
                "Java", "java", ["java"], JAVA_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, brackets=C_BRACKETS,
                formatter=tool("google-java-format", ["-"]),
                run=tool("java", ["{file}"]),
                build=tool("javac", ["{file}"]),
            ),
        },
        "snippets": {
            "java": {
                "class": {"prefix": "class", "body": ["public class ${1:Name} {", "    ${2:}", "}"]},
                "main": {"prefix": "main", "body": ["public static void main(String[] args) {", "    ${1:System.out.println(\"Hello, world!\");}", "}"]},
                "interface": {"prefix": "interface", "body": ["public interface ${1:Name} {", "    ${2:void method();}", "}"]},
                "record": {"prefix": "record", "body": ["public record ${1:Name}(${2:String value}) {}"]},
                "try": {"prefix": "try", "body": ["try {", "    ${1:}", "} catch (${2:Exception} e) {", "    ${3:}", "}"]},
                "for": {"prefix": "for", "body": ["for (${1:var item} : ${2:items}) {", "    ${3:}", "}"]},
            },
        },
        "servers": {
            "jdtls": {"name": "Eclipse JDT LS", "command": "jdtls", "args": [], "language": "java"},
        },
        "tools": ["google-java-format (formatter)", "java {file} (run)", "javac {file} (build)"],
        "features": ["Syntax highlighting", "Snippets", "Eclipse JDT LS IntelliSense", "google-java-format formatting", "Java runner & compiler"],
        "sources": [
            "zed-extensions/java — https://github.com/zed-extensions/java",
            "Zed Java language support — https://zed.dev/docs/languages/java",
        ],
    },
    {
        "id": "javascript",
        "name": "JavaScript & TypeScript",
        "description": "JavaScript and TypeScript support with TypeScript Language Server, Prettier, Node runner and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["javascript", "typescript", "node", "prettier", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["js", "mjs", "cjs", "ts", "mts", "cts"],
        "languages": {
            "javascript": lang(
                "JavaScript", "javascript", ["js", "mjs", "cjs"], JS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("node", ["{file}"]),
            ),
            "typescript": lang(
                "TypeScript", "typescript", ["ts", "mts", "cts"], TS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("npx", ["tsx", "{file}"]),
                build=tool("npx", ["tsc", "--noEmit"]),
            ),
        },
        "snippets": {
            "javascript": {
                "log": {"prefix": "log", "body": ["console.log(${1:value});"]},
                "fn": {"prefix": "fn", "body": ["function ${1:name}(${2:args}) {", "    ${3:}", "}"]},
                "arrow": {"prefix": "arrow", "body": ["const ${1:name} = (${2:args}) => {", "    ${3:}", "};"]},
                "class": {"prefix": "class", "body": ["class ${1:Name} {", "    constructor(${2:args}) {", "        ${3:}", "    }", "}"]},
                "async": {"prefix": "async", "body": ["async function ${1:name}(${2:args}) {", "    ${3:await Promise.resolve();}", "}"]},
                "import": {"prefix": "import", "body": ["import { ${1:name} } from \"${2:module}\";"]},
                "foreach": {"prefix": "foreach", "body": ["${1:items}.forEach((item) => {", "    ${2:}", "});"]},
                "fetch": {"prefix": "fetch", "body": ["const response = await fetch(\"${1:url}\");", "const data = await response.json();"]},
            },
            "typescript": {
                "interface": {"prefix": "interface", "body": ["interface ${1:Name} {", "    ${2:field}: ${3:string};", "}"]},
                "type": {"prefix": "type", "body": ["type ${1:Name} = ${2:string};"]},
                "enum": {"prefix": "enum", "body": ["enum ${1:Name} {", "    ${2:Value},", "}"]},
                "generic": {"prefix": "generic", "body": ["function ${1:name}<T>(${2:value}: T): T {", "    return ${2:value};", "}"]},
                "async": {"prefix": "async", "body": ["async function ${1:name}(${2:args}): Promise<${3:void}> {", "    ${4:}", "}"]},
            },
        },
        "servers": {
            "typescript_language_server": {
                "name": "TypeScript Language Server",
                "command": "typescript-language-server",
                "args": ["--stdio"],
                "languages": ["javascript", "typescript"],
            },
        },
        "tools": ["prettier (formatter)", "node {file} (JavaScript run)", "npx tsx {file} (TypeScript run)", "npx tsc --noEmit (build)"],
        "features": ["Syntax highlighting", "Snippets", "TypeScript Language Server IntelliSense", "Prettier formatting", "Node & tsx runners"],
        "sources": [
            "Zed JavaScript/TypeScript support (typescript-language-server) — https://zed.dev/docs/languages/javascript",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "react",
        "name": "React",
        "description": "React JSX/TSX language support with hooks snippets, TypeScript/ESLint IntelliSense and Prettier.",
        "categories": ["Frameworks"],
        "tags": ["react", "jsx", "tsx", "hooks", "framework"],
        "priority": 20,
        "featured": True,
        "pathSuffixes": ["jsx", "tsx"],
        "contentSuffixes": ["js", "mjs", "cjs", "ts", "mts", "cts"],
        "contentMarkers": [
            "from 'react'", 'from "react"', "from 'react/", 'from "react/',
            "require('react')", 'require("react")', "react.", "usestate(",
            "useeffect(", "usememo(", "usecallback(", "usecontext(", "createroot(",
            "reactdom",
        ],
        "languages": {
            "javascriptreact": lang(
                "JavaScript React (JSX)", "javascriptreact", ["jsx"], JS_KEYWORDS + ["React", "Fragment", "useState", "useEffect"],
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("node", ["{file}"]),
            ),
            "typescriptreact": lang(
                "TypeScript React (TSX)", "typescriptreact", ["tsx"], TS_KEYWORDS + ["React", "Fragment", "useState", "useEffect"],
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("npx", ["tsx", "{file}"]),
                build=tool("npx", ["tsc", "--noEmit"]),
            ),
            "javascript": lang(
                "JavaScript", "javascript", ["js", "mjs", "cjs"], JS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("node", ["{file}"]),
            ),
            "typescript": lang(
                "TypeScript", "typescript", ["ts", "mts", "cts"], TS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("npx", ["tsx", "{file}"]),
                build=tool("npx", ["tsc", "--noEmit"]),
            ),
        },
        "snippets": {
            "javascriptreact": {
                "rfc": {"prefix": "rfc", "body": ["import React from \"react\";", "", "export default function ${1:Component}() {", "    return (", "        <div>${2:${1:Component}}</div>", "    );", "}"]},
                "rafce": {"prefix": "rafce", "body": ["import React from \"react\";", "", "const ${1:Component} = () => {", "    return <div>${2:${1:Component}}</div>;", "};", "", "export default ${1:Component};"]},
                "usestate": {"prefix": "usestate", "body": ["const [${1:state}, set${2:State}] = useState(${3:initial});"]},
                "useeffect": {"prefix": "useeffect", "body": ["useEffect(() => {", "    ${1:}", "    return () => {", "        ${2:}", "    };", "}, [${3:}]);"]},
                "usememo": {"prefix": "usememo", "body": ["const ${1:value} = useMemo(() => ${2:compute()}, [${3:deps}]);"]},
                "usecallback": {"prefix": "usecallback", "body": ["const ${1:handler} = useCallback((${2:args}) => {", "    ${3:}", "}, [${4:deps}]);"]},
                "usecontext": {"prefix": "usecontext", "body": ["const ${1:value} = useContext(${2:Context});"]},
                "memo": {"prefix": "memo", "body": ["export default React.memo(${1:Component});"]},
            },
            "typescriptreact": {
                "rfc": {"prefix": "rfc", "body": ["import React from \"react\";", "", "type ${1:Props} = {", "    ${2:title}: string;", "};", "", "export default function ${3:Component}({ ${2:title} }: ${1:Props}) {", "    return <div>{${2:title}}</div>;", "}"]},
                "rafce": {"prefix": "rafce", "body": ["import React from \"react\";", "", "const ${1:Component}: React.FC = () => {", "    return <div>${2:${1:Component}}</div>;", "};", "", "export default ${1:Component};"]},
                "usestate": {"prefix": "usestate", "body": ["const [${1:state}, set${2:State}] = useState<${3:string}>(${4:\"\"});"]},
                "useeffect": {"prefix": "useeffect", "body": ["useEffect(() => {", "    ${1:}", "    return () => {", "        ${2:}", "    };", "}, [${3:}]);"]},
                "props": {"prefix": "props", "body": ["interface ${1:Props} {", "    ${2:title}: ${3:string};", "}", "", "export function ${4:Component}({ ${2:title} }: ${1:Props}) {", "    return <div>{${2:title}}</div>;", "}"]},
                "usecontext": {"prefix": "usecontext", "body": ["const ${1:value} = useContext(${2:Context});"]},
            },
            "javascript": {
                "usestate": {"prefix": "usestate", "body": ["const [${1:state}, set${2:State}] = useState(${3:initial});"]},
                "useeffect": {"prefix": "useeffect", "body": ["useEffect(() => {", "    ${1:}", "    return () => {", "        ${2:}", "    };", "}, [${3:}]);"]},
            },
            "typescript": {
                "usestate": {"prefix": "usestate", "body": ["const [${1:state}, set${2:State}] = useState<${3:string}>(${4:\"\"});"]},
                "useeffect": {"prefix": "useeffect", "body": ["useEffect(() => {", "    ${1:}", "    return () => {", "        ${2:}", "    };", "}, [${3:}]);"]},
            },
        },
        "servers": {
            "typescript_language_server": {
                "name": "TypeScript Language Server",
                "command": "typescript-language-server",
                "args": ["--stdio"],
                "languages": ["javascriptreact", "typescriptreact", "javascript", "typescript"],
            },
        },
        "tools": ["prettier (formatter)", "node/tsx runners", "tsc --noEmit (build)"],
        "features": ["JSX/TSX syntax highlighting", "React hooks & component snippets", "TypeScript Language Server IntelliSense", "Prettier formatting", "React content detection"],
        "sources": [
            "zed-extensions/react-snippets — https://github.com/zed-industries/extensions",
            "Zed extension registry — https://github.com/zed-industries/extensions",
            "Zed language extensions docs — https://zed.dev/docs/extensions/languages",
        ],
    },
    {
        "id": "angular",
        "name": "Angular",
        "description": "Angular framework support with TypeScript/HTML template syntax, Angular Language Service, snippets and CLI tasks.",
        "categories": ["Frameworks"],
        "tags": ["angular", "typescript", "html", "ngserver", "framework"],
        "priority": 20,
        "featured": True,
        "pathSuffixes": [
            "component.ts", "component.html", "service.ts", "module.ts", "directive.ts",
            "pipe.ts", "guard.ts", "component.scss", "component.css",
        ],
        "contentSuffixes": ["ts", "html", "htm"],
        "contentMarkers": [
            "@angular/", "@component(", "@injectable(", "@ngmodule(", "*ngif", "*ngfor",
            "*ngswitch", "[(ngmodel)]", "[ngclass]", "[ngstyle]", "<router-outlet",
            "ngoninit", "formcontrol", "formgroup", "routerlink", "| async",
        ],
        "languages": {
            "typescript": lang(
                "TypeScript (Angular)", "typescript",
                ["ts", "mts", "cts", "component.ts", "service.ts", "module.ts", "directive.ts", "pipe.ts", "guard.ts"],
                ANGULAR_TS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("npx", ["ng", "serve"]),
                build=tool("npx", ["ng", "build"]),
            ),
            "html": lang(
                "HTML (Angular)", "html",
                ["html", "htm", "component.html"],
                ANGULAR_HTML_KEYWORDS,
                block_comment={"start": "<!--", "end": "-->"},
                tab_size=2, brackets=HTML_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
                run=tool("npx", ["ng", "serve"]),
                build=tool("npx", ["ng", "build"]),
            ),
        },
        "snippets": {
            "typescript": {
                "component": {"prefix": "component", "body": ["import { Component } from \"@angular/core\";", "", "@Component({", "    selector: \"app-${1:name}\",", "    templateUrl: \"./${1:name}.component.html\",", "    styleUrls: [\"./${1:name}.component.css\"],", "})", "export class ${2:Name}Component {", "    ${3:}", "}"]},
                "service": {"prefix": "service", "body": ["import { Injectable } from \"@angular/core\";", "", "@Injectable({ providedIn: \"root\" })", "export class ${1:Name}Service {", "    ${2:}", "}"]},
                "module": {"prefix": "module", "body": ["import { NgModule } from \"@angular/core\";", "", "@NgModule({", "    declarations: [${1:}],", "    imports: [${2:}],", "    exports: [${3:}],", "})", "export class ${4:Name}Module {}"]},
                "input": {"prefix": "input", "body": ["@Input() ${1:name}: ${2:string} = \"\";"]},
                "output": {"prefix": "output", "body": ["@Output() ${1:changed} = new EventEmitter<${2:string}>();"]},
                "ngoninit": {"prefix": "ngoninit", "body": ["ngOnInit(): void {", "    ${1:}", "}"]},
                "signal": {"prefix": "signal", "body": ["readonly ${1:count} = signal(${2:0});"]},
                "inject": {"prefix": "inject", "body": ["private readonly ${1:service} = inject(${2:Service});"]},
            },
            "html": {
                "ngif": {"prefix": "ngif", "body": ["<div *ngIf=\"${1:condition}\">", "    ${2:}", "</div>"]},
                "ngfor": {"prefix": "ngfor", "body": ["<div *ngFor=\"let ${1:item} of ${2:items}\">", "    {{ ${1:item} }}", "</div>"]},
                "ngmodel": {"prefix": "ngmodel", "body": ["<input [(ngModel)]=\"${1:value}\" name=\"${2:name}\" />"]},
                "router": {"prefix": "router", "body": ["<router-outlet />"]},
                "async": {"prefix": "async", "body": ["<ng-container *ngIf=\"${1:obs$} | async as ${2:value}\">", "    {{ ${2:value} }}", "</ng-container>"]},
                "form": {"prefix": "form", "body": ["<form [formGroup]=\"${1:form}\" (ngSubmit)=\"${2:onSubmit}()\">", "    ${3:}", "</form>"]},
            },
        },
        "servers": {
            "angular_language_server": {
                "name": "Angular Language Service",
                "command": "ngserver",
                "args": ["--stdio"],
                "language": "html",
            },
            "typescript_language_server": {
                "name": "TypeScript Language Server",
                "command": "typescript-language-server",
                "args": ["--stdio"],
                "language": "typescript",
            },
        },
        "grammars": {
            "typescript": "https://github.com/tree-sitter/tree-sitter-typescript",
            "html": "https://github.com/tree-sitter/tree-sitter-html",
        },
        "tools": ["prettier (formatter)", "ng serve (run)", "ng build (build)"],
        "features": ["TypeScript + Angular HTML syntax highlighting", "Angular component/service/template snippets", "Angular Language Service + TypeScript LSP", "Prettier formatting", "Angular CLI run/build tasks"],
        "sources": [
            "nathansbradshaw/zed-angular — https://github.com/nathansbradshaw/zed-angular",
            "moddi3/angular-zed — https://github.com/moddi3/angular-zed",
            "Zed extension registry (angular) — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "django",
        "name": "Django",
        "description": "Django framework support with Django template syntax, template/Python snippets, Django Language Server and project detection.",
        "categories": ["Frameworks"],
        "tags": ["django", "python", "templates", "djls", "framework"],
        "priority": 20,
        "featured": True,
        "pathSuffixes": ["djhtml", "django", "djt", "dj.html", "dj.md", "dj.txt"],
        "fileNames": [
            "manage.py", "settings.py", "urls.py", "wsgi.py", "asgi.py", "models.py",
            "views.py", "admin.py", "forms.py", "serializers.py", "apps.py",
        ],
        "contentSuffixes": ["py", "html", "htm", "md", "txt"],
        "contentMarkers": [
            "from django", "import django", "django.", "{% extends", "{% load", "{% block",
            "{% url", "{% csrf_token", "{% include", "{% for", "{% if", "{% static",
            "get_object_or_404", "models.model", "models.charfield", "render(request",
            "django.conf", "django.db",
        ],
        "languages": {
            "python": lang(
                "Python (Django)", "python", ["py", "pyw", "pyi"], PYTHON_KEYWORDS,
                line_comments=["#"], tab_size=4, indent_after=[":"],
                shebang_patterns=["python", "pypy"], brackets=C_BRACKETS,
                formatter=tool("ruff", ["format", "--stdin-filename", "{file}", "-"]),
                run=tool("python", ["{file}"]),
            ),
            "html": lang(
                "HTML (Django)", "html", ["html", "htm", "djhtml", "dj.html"],
                DJANGO_HTML_KEYWORDS,
                block_comment={"start": "{#", "end": "#}"},
                tab_size=2, brackets=HTML_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
            ),
        },
        "snippets": {
            "python": {
                "model": {"prefix": "model", "body": ["class ${1:Name}(models.Model):", "    ${2:field} = models.CharField(max_length=${3:255})", "", "    def __str__(self) -> str:", "        return self.${2:field}"]},
                "view": {"prefix": "view", "body": ["def ${1:view_name}(request):", "    ${2:context = {}}", "    return render(request, \"${3:template.html}\", ${2:context})"]},
                "url": {"prefix": "url", "body": ["path(\"${1:route}/\", views.${2:view}, name=\"${3:name}\"),"]},
                "form": {"prefix": "form", "body": ["class ${1:Name}Form(forms.ModelForm):", "    class Meta:", "        model = ${2:Model}", "        fields = [\"${3:field}\"]"]},
                "admin": {"prefix": "admin", "body": ["@admin.register(${1:Model})", "class ${1:Model}Admin(admin.ModelAdmin):", "    list_display = (\"${2:field}\",)"]},
                "test": {"prefix": "test", "body": ["class ${1:Name}Tests(TestCase):", "    def test_${2:name}(self):", "        self.assertEqual(${3:1}, ${4:1})"]},
            },
            "html": {
                "extends": {"prefix": "extends", "body": ["{% extends \"${1:base.html}\" %}", "", "{% block ${2:content} %}", "    ${3:}", "{% endblock ${2:content} %}"]},
                "block": {"prefix": "block", "body": ["{% block ${1:content} %}", "    ${2:}", "{% endblock ${1:content} %}"]},
                "url": {"prefix": "url", "body": ["{% url '${1:view_name}' ${2:arg} %}"]},
                "static": {"prefix": "static", "body": ["{% load static %}", "<link rel=\"stylesheet\" href=\"{% static '${1:css/style.css}' %}\">"]},
                "csrf": {"prefix": "csrf", "body": ["<form method=\"post\">", "    {% csrf_token %}", "    {{ form.as_p }}", "    <button type=\"submit\">${1:Save}</button>", "</form>"]},
                "for": {"prefix": "for", "body": ["{% for ${1:item} in ${2:items} %}", "    {{ ${1:item} }}", "{% empty %}", "    ${3:No items.}", "{% endfor %}"]},
                "if": {"prefix": "if", "body": ["{% if ${1:condition} %}", "    ${2:}", "{% else %}", "    ${3:}", "{% endif %}"]},
                "include": {"prefix": "include", "body": ["{% include \"${1:partial.html}\" %}"]},
            },
        },
        "servers": {
            "django_language_server": {
                "name": "Django Language Server",
                "command": "djls",
                "args": [],
                "language": "html",
            },
            "typescript_language_server": {
                "name": "Python Language Server",
                "command": "basedpyright-langserver",
                "args": ["--stdio"],
                "language": "python",
            },
        },
        "grammars": {
            "html": "https://github.com/joshuadavidthomas/tree-sitter-htmldjango",
            "python": "https://github.com/tree-sitter/tree-sitter-python",
        },
        "tools": ["ruff format (Python formatter)", "prettier (template formatter)", "python {file} (run)"],
        "features": ["Django template syntax highlighting", "Django template & Python snippets", "Django Language Server (djls)", "Django project/file detection", "Python + HTML support"],
        "sources": [
            "joshuadavidthomas/zed-django — https://github.com/joshuadavidthomas/zed-django",
            "joshuadavidthomas/django-language-server — https://github.com/joshuadavidthomas/django-language-server",
            "fourdigits/django-template-lsp — https://github.com/fourdigits/django-template-lsp",
        ],
    },
    {
        "id": "html-css",
        "name": "HTML, CSS & SCSS",
        "description": "HTML, CSS, SCSS, Sass and Less language support with HTML/CSS language servers, Prettier and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["html", "css", "scss", "sass", "less", "language"],
        "priority": 10,
        "featured": True,
        "pathSuffixes": ["html", "htm", "xhtml", "css", "scss", "sass", "less"],
        "languages": {
            "html": lang(
                "HTML", "html", ["html", "htm", "xhtml"], HTML_KEYWORDS,
                block_comment={"start": "<!--", "end": "-->"},
                tab_size=2, brackets=HTML_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
            ),
            "css": lang(
                "CSS / SCSS / Less", "css", ["css", "scss", "sass", "less"], CSS_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
            ),
        },
        "snippets": {
            "html": {
                "html5": {"prefix": "html5", "body": ["<!DOCTYPE html>", "<html lang=\"en\">", "<head>", "    <meta charset=\"UTF-8\" />", "    <meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\" />", "    <title>${1:Document}</title>", "</head>", "<body>", "    ${2:}", "</body>", "</html>"]},
                "div": {"prefix": "div", "body": ["<div class=\"${1:class}\">", "    ${2:}", "</div>"]},
                "link": {"prefix": "link", "body": ["<link rel=\"stylesheet\" href=\"${1:style.css}\" />"]},
                "script": {"prefix": "script", "body": ["<script src=\"${1:script.js}\" defer></script>"]},
                "img": {"prefix": "img", "body": ["<img src=\"${1:image.png}\" alt=\"${2:description}\" />"]},
                "form": {"prefix": "form", "body": ["<form action=\"${1:/submit}\" method=\"post\">", "    ${2:}", "    <button type=\"submit\">${3:Submit}</button>", "</form>"]},
            },
            "css": {
                "flex": {"prefix": "flex", "body": ["display: flex;", "align-items: center;", "justify-content: ${1:space-between};", "gap: ${2:8px};"]},
                "grid": {"prefix": "grid", "body": ["display: grid;", "grid-template-columns: repeat(${1:3}, minmax(0, 1fr));", "gap: ${2:16px};"]},
                "media": {"prefix": "media", "body": ["@media (max-width: ${1:768px}) {", "    ${2:}", "}"]},
                "font": {"prefix": "font", "body": ["font-family: ${1:Inter}, sans-serif;", "font-size: ${2:14px};", "line-height: ${3:1.5};"]},
                "transition": {"prefix": "transition", "body": ["transition: ${1:all} ${2:150ms} ${3:ease};"]},
            },
        },
        "servers": {
            "html_language_server": {"name": "HTML Language Server", "command": "vscode-html-language-server", "args": ["--stdio"], "language": "html"},
            "css_language_server": {"name": "CSS Language Server", "command": "vscode-css-language-server", "args": ["--stdio"], "language": "css"},
        },
        "grammars": {
            "html": "https://github.com/tree-sitter/tree-sitter-html",
            "css": "https://github.com/tree-sitter/tree-sitter-css",
        },
        "tools": ["prettier (formatter)"],
        "features": ["HTML/CSS/SCSS syntax highlighting", "HTML & CSS snippets", "HTML/CSS language servers", "Prettier formatting", "Emmet-friendly HTML editing"],
        "sources": [
            "Zed HTML/CSS language support — https://zed.dev/docs/languages/html",
            "zed-extensions/emmet — https://github.com/zed-extensions/emmet",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "shell",
        "name": "Shell Script",
        "description": "Bash, Zsh and POSIX shell support with bash-language-server, shfmt, syntax checks and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["shell", "bash", "zsh", "sh", "language"],
        "priority": 10,
        "pathSuffixes": ["sh", "bash", "zsh", "ksh"],
        "fileNames": [".bashrc", ".zshrc", ".profile", ".bash_profile"],
        "languages": {
            "shell": lang(
                "Shell Script", "shell", ["sh", "bash", "zsh", "ksh"], SHELL_KEYWORDS,
                line_comments=["#"], tab_size=2,
                shebang_patterns=["/sh", "bash", "zsh"],
                brackets=C_BRACKETS,
                formatter=tool("shfmt", []),
                run=tool("bash", ["{file}"]),
                build=tool("bash", ["-n", "{file}"]),
            ),
        },
        "snippets": {
            "shell": {
                "shebang": {"prefix": "shebang", "body": ["#!/usr/bin/env bash", "set -euo pipefail", "", "${1:}"]},
                "if": {"prefix": "if", "body": ["if [[ ${1:condition} ]]; then", "    ${2:}", "fi"]},
                "for": {"prefix": "for", "body": ["for ${1:item} in ${2:items}; do", "    ${3:}", "done"]},
                "while": {"prefix": "while", "body": ["while ${1:condition}; do", "    ${2:}", "done"]},
                "func": {"prefix": "func", "body": ["${1:name}() {", "    ${2:}", "}"]},
                "case": {"prefix": "case", "body": ["case \"${1:value}\" in", "    ${2:pattern})", "        ${3:}", "        ;;", "esac"]},
            },
        },
        "servers": {
            "bash_language_server": {"name": "Bash Language Server", "command": "bash-language-server", "args": ["start"], "language": "shell"},
        },
        "grammars": {"shell": "https://github.com/tree-sitter/tree-sitter-bash"},
        "tools": ["shfmt (formatter)", "bash {file} (run)", "bash -n {file} (syntax check)"],
        "features": ["Shell syntax highlighting", "Shell snippets", "bash-language-server IntelliSense", "shfmt formatting", "Run & syntax check"],
        "sources": [
            "Zed shell support (bash-language-server) — https://zed.dev/docs/languages/shell",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "sql",
        "name": "SQL",
        "description": "SQL language support with sqls IntelliSense, formatting and query snippets.",
        "categories": ["Programming Languages"],
        "tags": ["sql", "database", "language"],
        "priority": 10,
        "pathSuffixes": ["sql"],
        "languages": {
            "sql": lang(
                "SQL", "sql", ["sql"], SQL_KEYWORDS,
                line_comments=["--"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, brackets=C_BRACKETS,
                formatter=tool("sqlformat", ["-"]),
            ),
        },
        "snippets": {
            "sql": {
                "select": {"prefix": "select", "body": ["SELECT ${1:columns}", "FROM ${2:table}", "WHERE ${3:condition};"]},
                "create": {"prefix": "create", "body": ["CREATE TABLE ${1:table} (", "    id INTEGER PRIMARY KEY,", "    ${2:name} TEXT NOT NULL", ");"]},
                "insert": {"prefix": "insert", "body": ["INSERT INTO ${1:table} (${2:columns})", "VALUES (${3:values});"]},
                "update": {"prefix": "update", "body": ["UPDATE ${1:table}", "SET ${2:column} = ${3:value}", "WHERE ${4:condition};"]},
                "join": {"prefix": "join", "body": ["SELECT *", "FROM ${1:left_table} l", "JOIN ${2:right_table} r ON r.${3:id} = l.${4:left_id};"]},
                "cte": {"prefix": "with", "body": ["WITH ${1:cte} AS (", "    SELECT ${2:columns} FROM ${3:table}", ")", "SELECT * FROM ${1:cte};"]},
            },
        },
        "servers": {
            "sqls": {"name": "sqls", "command": "sqls", "args": [], "language": "sql"},
        },
        "grammars": {"sql": "https://github.com/DerekStride/tree-sitter-sql"},
        "tools": ["sqlformat (formatter)"],
        "features": ["SQL syntax highlighting", "SQL snippets", "sqls IntelliSense", "sqlformat formatting"],
        "sources": [
            "Zed SQL support — https://zed.dev/docs/languages/sql",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "json",
        "name": "JSON",
        "description": "JSON, JSONC and JSON5 language support with JSON language server, jq formatting and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["json", "jsonc", "language"],
        "priority": 10,
        "pathSuffixes": ["json", "jsonc", "json5", "geojson", "webmanifest"],
        "fileNames": ["package.json", "tsconfig.json", "composer.json"],
        "languages": {
            "json": lang(
                "JSON", "json", ["json", "jsonc", "json5", "geojson", "webmanifest"],
                ["false", "null", "true"], tab_size=2, brackets=C_BRACKETS,
                formatter=tool("jq", ["."]),
            ),
        },
        "snippets": {
            "json": {
                "object": {"prefix": "object", "body": ["{", "    \"${1:key}\": \"${2:value}\"", "}"]},
                "array": {"prefix": "array", "body": ["[", "    ${1:}", "]"]},
                "package": {"prefix": "package", "body": ["{", "    \"name\": \"${1:package}\",", "    \"version\": \"0.1.0\",", "    \"scripts\": {", "        \"start\": \"${2:node index.js}\"", "    }", "}"]},
            },
        },
        "servers": {
            "json_language_server": {"name": "JSON Language Server", "command": "vscode-json-language-server", "args": ["--stdio"], "language": "json"},
        },
        "grammars": {"json": "https://github.com/tree-sitter/tree-sitter-json"},
        "tools": ["jq (formatter)"],
        "features": ["JSON syntax highlighting", "JSON snippets", "JSON Language Server schema validation", "jq formatting"],
        "sources": [
            "Zed JSON support — https://zed.dev/docs/languages/json",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "yaml",
        "name": "YAML",
        "description": "YAML language support with YAML Language Server schema validation and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["yaml", "yml", "language"],
        "priority": 10,
        "pathSuffixes": ["yaml", "yml"],
        "languages": {
            "yaml": lang(
                "YAML", "yaml", ["yaml", "yml"], ["false", "null", "true", "yes", "no", "on", "off"],
                line_comments=["#"], tab_size=2,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
            ),
        },
        "snippets": {
            "yaml": {
                "key": {"prefix": "key", "body": ["${1:key}: ${2:value}"]},
                "list": {"prefix": "list", "body": ["${1:key}:", "  - ${2:item}"]},
                "compose": {"prefix": "compose", "body": ["services:", "  ${1:app}:", "    image: ${2:image:latest}", "    ports:", "      - \"${3:8080}:8080\""]},
                "workflow": {"prefix": "workflow", "body": ["name: ${1:CI}", "on: [push]", "jobs:", "  build:", "    runs-on: ubuntu-latest", "    steps:", "      - uses: actions/checkout@v4", "      - run: ${2:make test}"]},
            },
        },
        "servers": {
            "yaml_language_server": {"name": "YAML Language Server", "command": "yaml-language-server", "args": ["--stdio"], "language": "yaml"},
        },
        "grammars": {"yaml": "https://github.com/tree-sitter-grammars/tree-sitter-yaml"},
        "tools": ["prettier (formatter)"],
        "features": ["YAML syntax highlighting", "YAML snippets", "YAML Language Server schema validation", "Prettier formatting"],
        "sources": [
            "Zed YAML support — https://zed.dev/docs/languages/yaml",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "markdown",
        "name": "Markdown",
        "description": "Markdown and MDX support with Marksman LSP, Prettier formatting and documentation snippets.",
        "categories": ["Programming Languages"],
        "tags": ["markdown", "mdx", "docs", "language"],
        "priority": 10,
        "pathSuffixes": ["md", "markdown", "mdx"],
        "languages": {
            "markdown": lang(
                "Markdown", "markdown", ["md", "markdown", "mdx"], [],
                tab_size=2, brackets=C_BRACKETS,
                formatter=tool("prettier", ["--stdin-filepath={file}"]),
            ),
        },
        "snippets": {
            "markdown": {
                "heading": {"prefix": "h1", "body": ["# ${1:Heading}", ""]},
                "link": {"prefix": "link", "body": ["[${1:label}](${2:https://example.com})"]},
                "image": {"prefix": "img", "body": ["![${1:alt}](${2:image.png})"]},
                "code": {"prefix": "code", "body": ["```${1:language}", "${2:}", "```"]},
                "table": {"prefix": "table", "body": ["| ${1:Column} | ${2:Column} |", "| --- | --- |", "| ${3:Value} | ${4:Value} |"]},
                "todo": {"prefix": "todo", "body": ["- [ ] ${1:Task}"]},
                "frontmatter": {"prefix": "frontmatter", "body": ["---", "title: ${1:Title}", "description: ${2:Description}", "---", ""]},
            },
        },
        "servers": {
            "marksman": {"name": "Marksman", "command": "marksman", "args": ["server"], "language": "markdown"},
        },
        "grammars": {"markdown": "https://github.com/tree-sitter-grammars/tree-sitter-markdown"},
        "tools": ["prettier (formatter)"],
        "features": ["Markdown syntax highlighting", "Documentation snippets", "Marksman IntelliSense", "Prettier formatting"],
        "sources": [
            "Zed Markdown support (marksman) — https://zed.dev/docs/languages/markdown",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "cmake",
        "name": "CMake",
        "description": "CMake language support with cmake-language-server, cmake-format, configure/build tasks and snippets.",
        "categories": ["Tools"],
        "tags": ["cmake", "build", "language"],
        "priority": 10,
        "pathSuffixes": ["cmake"],
        "fileNames": ["CMakeLists.txt"],
        "languages": {
            "cmake": lang(
                "CMake", "cmake", ["cmake"], CMAKE_KEYWORDS,
                file_names=["CMakeLists.txt"],
                line_comments=["#"], tab_size=2, brackets=C_BRACKETS,
                formatter=tool("cmake-format", ["-"]),
                run=tool("cmake", ["--build", "build"]),
                build=tool("cmake", ["-S", ".", "-B", "build"]),
            ),
        },
        "snippets": {
            "cmake": {
                "project": {"prefix": "project", "body": ["cmake_minimum_required(VERSION 3.20)", "project(${1:Project} LANGUAGES CXX)", "", "set(CMAKE_CXX_STANDARD 20)", "set(CMAKE_CXX_STANDARD_REQUIRED ON)", ""]},
                "exe": {"prefix": "exe", "body": ["add_executable(${1:app}", "    ${2:src/main.cpp}", ")"]},
                "lib": {"prefix": "lib", "body": ["add_library(${1:lib} STATIC", "    ${2:src/lib.cpp}", ")"]},
                "link": {"prefix": "link", "body": ["target_link_libraries(${1:app} PRIVATE ${2:lib})"]},
                "find": {"prefix": "find", "body": ["find_package(${1:Package} REQUIRED)"]},
                "option": {"prefix": "option", "body": ["option(${1:OPTION} \"${2:Description}\" ${3:OFF})"]},
                "install": {"prefix": "install", "body": ["install(TARGETS ${1:app} RUNTIME DESTINATION bin)"]},
            },
        },
        "servers": {
            "cmake_language_server": {"name": "CMake Language Server", "command": "cmake-language-server", "args": [], "language": "cmake"},
        },
        "grammars": {"cmake": "https://github.com/uyha/tree-sitter-cmake"},
        "tools": ["cmake-format (formatter)", "cmake --build build (run)", "cmake -S . -B build (build)"],
        "features": ["CMake syntax highlighting", "CMake snippets", "cmake-language-server IntelliSense", "cmake-format formatting", "Configure & build tasks"],
        "sources": [
            "Zed CMake support — https://zed.dev/docs/languages/cmake",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "ruby",
        "name": "Ruby",
        "description": "Ruby language support with Solargraph IntelliSense, Ruby runner and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["ruby", "rails", "solargraph", "language"],
        "priority": 10,
        "pathSuffixes": ["rb", "rake", "gemspec", "ru"],
        "fileNames": ["Gemfile", "Rakefile", "Guardfile", "Podfile"],
        "languages": {
            "ruby": lang(
                "Ruby", "ruby", ["rb", "rake", "gemspec", "ru"], RUBY_KEYWORDS,
                file_names=["Gemfile", "Rakefile", "Guardfile", "Podfile"],
                line_comments=["#"], tab_size=2, brackets=C_BRACKETS,
                shebang_patterns=["ruby"], run=tool("ruby", ["{file}"]),
            ),
        },
        "snippets": {
            "ruby": {
                "class": {"prefix": "class", "body": ["class ${1:Name}", "  def initialize(${2:args})", "    ${3:}", "  end", "end"]},
                "def": {"prefix": "def", "body": ["def ${1:name}(${2:args})", "  ${3:}", "end"]},
                "module": {"prefix": "module", "body": ["module ${1:Name}", "  ${2:}", "end"]},
                "each": {"prefix": "each", "body": ["${1:items}.each do |${2:item}|", "  ${3:}", "end"]},
                "require": {"prefix": "require", "body": ["require \"${1:library}\""]},
                "test": {"prefix": "test", "body": ["RSpec.describe ${1:ClassName} do", "  it \"${2:does something}\" do", "    expect(${3:value}).to eq(${4:expected})", "  end", "end"]},
            },
        },
        "servers": {
            "solargraph": {"name": "Solargraph", "command": "solargraph", "args": ["stdio"], "language": "ruby"},
        },
        "grammars": {"ruby": "https://github.com/tree-sitter/tree-sitter-ruby"},
        "tools": ["ruby {file} (run)"],
        "features": ["Ruby syntax highlighting", "Ruby snippets", "Solargraph IntelliSense", "Ruby runner"],
        "sources": [
            "Zed Ruby support (solargraph) — https://zed.dev/docs/languages/ruby",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "php",
        "name": "PHP",
        "description": "PHP language support with Intelephense IntelliSense, PHP runner and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["php", "laravel", "intelephense", "language"],
        "priority": 10,
        "pathSuffixes": ["php", "phtml", "php5", "phps"],
        "languages": {
            "php": lang(
                "PHP", "php", ["php", "phtml", "php5", "phps"], PHP_KEYWORDS,
                line_comments=["//"], block_comment={"start": "/*", "end": "*/"},
                tab_size=4, brackets=C_BRACKETS,
                run=tool("php", ["{file}"]),
            ),
        },
        "snippets": {
            "php": {
                "class": {"prefix": "class", "body": ["<?php", "", "class ${1:Name}", "{", "    public function __construct(${2:args})", "    {", "        ${3:}", "    }", "}"]},
                "function": {"prefix": "function", "body": ["function ${1:name}(${2:args}): ${3:void}", "{", "    ${4:}", "}"]},
                "echo": {"prefix": "echo", "body": ["echo ${1:\"Hello, world!\"};"]},
                "foreach": {"prefix": "foreach", "body": ["foreach (${1:$items} as ${2:$item}) {", "    ${3:}", "}"]},
                "namespace": {"prefix": "namespace", "body": ["namespace ${1:App};"]},
                "try": {"prefix": "try", "body": ["try {", "    ${1:}", "} catch (\\${2:Throwable} $e) {", "    ${3:}", "}"]},
            },
        },
        "servers": {
            "intelephense": {"name": "Intelephense", "command": "intelephense", "args": ["--stdio"], "language": "php"},
        },
        "grammars": {"php": "https://github.com/tree-sitter/tree-sitter-php"},
        "tools": ["php {file} (run)"],
        "features": ["PHP syntax highlighting", "PHP snippets", "Intelephense IntelliSense", "PHP runner"],
        "sources": [
            "Zed PHP support (intelephense) — https://zed.dev/docs/languages/php",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "toml",
        "name": "TOML",
        "description": "TOML language support with Taplo LSP, formatting and configuration snippets.",
        "categories": ["Programming Languages"],
        "tags": ["toml", "cargo", "taplo", "language"],
        "priority": 10,
        "pathSuffixes": ["toml"],
        "fileNames": ["Cargo.toml", "pyproject.toml", "Cargo.lock", "extensions.toml"],
        "languages": {
            "toml": lang(
                "TOML", "toml", ["toml"], ["true", "false"],
                line_comments=["#"], tab_size=2, brackets=C_BRACKETS,
                formatter=tool("taplo", ["format", "-"]),
            ),
        },
        "snippets": {
            "toml": {
                "table": {"prefix": "table", "body": ["[${1:table}]", "${2:key} = \"${3:value}\""]},
                "array_table": {"prefix": "arraytable", "body": ["[[${1:items}]]", "${2:key} = \"${3:value}\""]},
                "key": {"prefix": "key", "body": ["${1:key} = \"${2:value}\""]},
                "array": {"prefix": "array", "body": ["${1:key} = [\"${2:item}\"]"]},
                "inline": {"prefix": "inline", "body": ["${1:key} = { ${2:name} = \"${3:value}\" }"]},
            },
        },
        "servers": {
            "taplo": {"name": "Taplo", "command": "taplo", "args": ["lsp", "stdio"], "language": "toml"},
        },
        "grammars": {"toml": "https://github.com/tree-sitter-grammars/tree-sitter-toml"},
        "tools": ["taplo format - (formatter)"],
        "features": ["TOML syntax highlighting", "TOML snippets", "Taplo LSP schema validation", "Taplo formatting"],
        "sources": [
            "Zed TOML support (taplo) — https://zed.dev/docs/languages/toml",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "dockerfile",
        "name": "Dockerfile",
        "description": "Dockerfile and Containerfile support with syntax highlighting, docker-langserver and container snippets.",
        "categories": ["Tools"],
        "tags": ["docker", "dockerfile", "containers", "language"],
        "priority": 10,
        "pathSuffixes": ["dockerfile"],
        "fileNames": ["Dockerfile", "Containerfile"],
        "languages": {
            "dockerfile": lang(
                "Dockerfile", "dockerfile", ["dockerfile"], DOCKER_KEYWORDS,
                file_names=["Dockerfile", "Containerfile"],
                line_comments=["#"], tab_size=4, brackets=C_BRACKETS,
            ),
        },
        "snippets": {
            "dockerfile": {
                "from": {"prefix": "from", "body": ["FROM ${1:ubuntu:24.04}"]},
                "run": {"prefix": "run", "body": ["RUN ${1:apt-get update && apt-get install -y ${2:package}}"]},
                "copy": {"prefix": "copy", "body": ["COPY ${1:.} ${2:/app}"]},
                "workdir": {"prefix": "workdir", "body": ["WORKDIR ${1:/app}"]},
                "expose": {"prefix": "expose", "body": ["EXPOSE ${1:8080}"]},
                "cmd": {"prefix": "cmd", "body": ["CMD [\"${1:node}\", \"${2:index.js}\"]"]},
                "multistage": {"prefix": "multistage", "body": ["FROM ${1:node:22} AS build", "WORKDIR /app", "COPY . .", "RUN ${2:npm ci && npm run build}", "", "FROM ${3:nginx:alpine}", "COPY --from=build /app/dist /usr/share/nginx/html"]},
            },
        },
        "servers": {
            "docker_language_server": {"name": "Docker Language Server", "command": "docker-langserver", "args": ["--stdio"], "language": "dockerfile"},
        },
        "grammars": {"dockerfile": "https://github.com/camdencheek/tree-sitter-dockerfile"},
        "tools": [],
        "features": ["Dockerfile syntax highlighting", "Dockerfile snippets", "Docker Language Server", "Multi-stage build snippets"],
        "sources": [
            "Zed Dockerfile support — https://zed.dev/docs/languages/dockerfile",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
    {
        "id": "xml",
        "name": "XML",
        "description": "XML, XSL, XSD and SVG support with syntax highlighting, LemMinX language server and snippets.",
        "categories": ["Programming Languages"],
        "tags": ["xml", "xsl", "xsd", "lemminx", "language"],
        "priority": 10,
        "pathSuffixes": ["xml", "xsl", "xslt", "xsd", "xhtml", "plist", "svg"],
        "languages": {
            "xml": lang(
                "XML", "xml", ["xml", "xsl", "xslt", "xsd", "xhtml", "plist", "svg"],
                ["xml", "version", "encoding", "stylesheet", "schema", "element", "attribute"],
                block_comment={"start": "<!--", "end": "-->"},
                tab_size=2, brackets=HTML_BRACKETS,
            ),
        },
        "snippets": {
            "xml": {
                "decl": {"prefix": "decl", "body": ["<?xml version=\"1.0\" encoding=\"UTF-8\"?>"]},
                "element": {"prefix": "element", "body": ["<${1:element}>${2:}</${1:element}>"]},
                "comment": {"prefix": "comment", "body": ["<!-- ${1:comment} -->"]},
                "cdata": {"prefix": "cdata", "body": ["<![CDATA[${1:data}]]>"]},
                "schema": {"prefix": "schema", "body": ["<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">", "    ${1:}", "</xs:schema>"]},
            },
        },
        "servers": {
            "lemminx": {"name": "LemMinX", "command": "lemminx", "args": [], "language": "xml"},
        },
        "grammars": {"xml": "https://github.com/tree-sitter-grammars/tree-sitter-xml"},
        "tools": [],
        "features": ["XML syntax highlighting", "XML snippets", "LemMinX IntelliSense", "Schema validation"],
        "sources": [
            "Zed XML support (lemminx) — https://zed.dev/docs/languages/xml",
            "Zed extension registry — https://github.com/zed-industries/extensions",
        ],
    },
]


def main():
    if DIST.exists():
        shutil.rmtree(DIST)
    DIST.mkdir(parents=True, exist_ok=True)
    catalog = []
    for ext in EXTENSIONS:
        ext.setdefault("version", VERSION)
        zip_path = build_extension(ext)
        catalog.append(
            {
                "id": ext["id"],
                "name": ext["name"],
                "version": ext["version"],
                "description": ext["description"],
                "publisher": ext.get("publisher", PUBLISHER),
                "authors": ext.get("authors", ["LazyCoder"]),
                "repository": ext.get("repository", f"https://github.com/{REPO}"),
                "downloadUrl": f"{DOWNLOAD_BASE}/{zip_path.name}",
                "homepage": f"https://github.com/{REPO}/tree/main/extensions/{ext['id']}",
                "source": ext.get("sources", [f"https://github.com/{REPO}/tree/main/extensions/{ext['id']}"])[0],
                "categories": ext.get("categories", []),
                "tags": ext.get("tags", []),
                "languages": [cfg["name"] for cfg in ext.get("languages", {}).values()],
                "pathSuffixes": ext.get("pathSuffixes", []),
                "fileNames": ext.get("fileNames", []),
                "contentSuffixes": ext.get("contentSuffixes", []),
                "contentMarkers": ext.get("contentMarkers", []),
                "features": ext.get("features", []),
                "provides": ext.get("features", []),
                "priority": ext.get("priority", 10),
                "featured": ext.get("featured", False),
                "size": zip_path.stat().st_size,
            }
        )
    catalog.sort(key=lambda item: item["id"])
    (ROOT / "catalog.json").write_text(json.dumps({"schema_version": 1, "release": RELEASE_TAG, "extensions": catalog}, indent=2) + "\n")
    print(f"Built {len(catalog)} extensions into {DIST}")
    for entry in catalog:
        print(f"  {entry['id']:12s} {entry['version']}  {entry['size']:6d} bytes  {entry['downloadUrl']}")


if __name__ == "__main__":
    main()
