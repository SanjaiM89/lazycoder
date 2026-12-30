# LazyCoder IDE Extensions

LazyCoder IDE ships with **AI Chat built in** and keeps language and framework
support in installable Zed-style binary extensions. Nothing is installed by
default: open the **Extensions** panel (`Ctrl+Shift+X`) or simply open a source
file and accept the bottom-right suggestion to install the matching extension.

## Distribution

Built packages are published as assets on the GitHub release
[`ide-extensions-v1`](https://github.com/SanjaiM89/lazycoder/releases/tag/ide-extensions-v1).
The IDE embeds `catalog.json` (at `:/extensions/catalog.json`) and downloads the
selected ZIP package from its release URL, reporting download and install
progress.

## Available extensions

| Extension | Language / framework | Highlights |
| --- | --- | --- |
| `python` | Python | basedpyright/Pyright LSP, Ruff formatting, snippets, runner |
| `rust` | Rust | rust-analyzer, rustfmt, Cargo run/build, snippets |
| `go` | Go | gopls, gofmt, go run/build, snippets |
| `cpp` | C / C++ | clangd, clang-format, CMake build, snippets |
| `java` | Java | Eclipse JDT LS, google-java-format, javac/java runner |
| `javascript` | JavaScript / TypeScript | TypeScript Language Server, Prettier, Node/tsx, tsc |
| `react` | React (JSX / TSX) | JSX/TSX syntax, hooks & component snippets, React content detection |
| `angular` | Angular | TypeScript + Angular HTML syntax, Angular Language Service, ng build/serve |
| `django` | Django | Django template syntax, Python + template snippets, `djls` LSP |
| `html-css` | HTML / CSS / SCSS / Sass / Less | HTML/CSS language servers, Prettier, snippets |
| `shell` | Bash / Zsh / POSIX shell | bash-language-server, shfmt, syntax check, runner |
| `sql` | SQL | sqls LSP, sqlformat, query snippets |
| `json` | JSON / JSONC / JSON5 | JSON Language Server, jq formatting, snippets |
| `yaml` | YAML | YAML Language Server, Prettier, compose/workflow snippets |
| `markdown` | Markdown / MDX | Marksman LSP, Prettier, documentation snippets |
| `cmake` | CMake | cmake-language-server, cmake-format, configure/build tasks |
| `ruby` | Ruby | Solargraph LSP, runner, snippets |
| `php` | PHP | Intelephense LSP, runner, snippets |
| `toml` | TOML | Taplo LSP/formatting, Cargo/pyproject snippets |
| `dockerfile` | Dockerfile / Containerfile | docker-langserver, multi-stage snippets |
| `xml` | XML / XSL / XSD / SVG | LemMinX LSP, schema snippets |

Each extension is a self-contained Zed-style binary package:

- `extension.toml` — manifest with `languages`, `snippets`, `features`, `grammars` and `language_servers`
- `extension.wasm` — compiled WebAssembly binary with a `lazycoder.metadata` custom section
- `languages/<id>/config.toml` — suffixes, comments, brackets, keywords, indent rules, formatter/run/build tools
- `snippets/<lang>.json` — VS Code-style snippets with `${1:placeholder}` support
- `README.md` — features, tools and upstream sources/inspiration

## Detection and suggestions

The host matches the opened file (and typed content) against catalog rules:

- Direct suffixes and special file names (`main.py`, `CMakeLists.txt`, `Dockerfile`, `manage.py`, `.component.ts`, `.jsx`, `.tsx`, …)
- Framework content markers (React imports/hooks, Angular decorators/`*ngIf`, Django `{% %}` tags and `from django` imports)
- Framework rules take priority over base language rules, while installed or disabled extensions are never suggested
- Suggestions are shown once per extension per IDE session, auto-dismiss, and avoid duplicate prompts

## Building and publishing

```bash
python3 extensions/scripts/build_extensions.py
```

This regenerates every `extensions/<id>/` folder, rebuilds `extension.wasm`,
writes `extensions/catalog.json` and packages release ZIPs in `extensions/dist/`.
Upload `extensions/dist/*.zip` and `extensions/catalog.json` to the
`ide-extensions-v1` GitHub release.

## Sources & maintained projects

Extension features follow the actively maintained Zed extension ecosystem and
language-server projects, including:

- [zed-industries/extensions](https://github.com/zed-industries/extensions) — central Zed extension registry
- [zed-extensions](https://github.com/zed-extensions) — official/community extensions such as `ty`, `emmet`, `java`
- [joshuadavidthomas/zed-django](https://github.com/joshuadavidthomas/zed-django) — Django templates + `djls` / `djlsp`
- [nathansbradshaw/zed-angular](https://github.com/nathansbradshaw/zed-angular) and [moddi3/angular-zed](https://github.com/moddi3/angular-zed) — Angular language service support
- [Zed language docs](https://zed.dev/docs/extensions/languages) — language extension architecture
