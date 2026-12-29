# Language packages

Drop a folder containing `language.json` under the application's writable
`languages` data directory to register a language without changing editor
code. The manifest format is declarative:

```json
{
  "id": "example",
  "name": "Example Language",
  "extensions": ["ex", "example"],
  "fileNames": ["Examplefile"],
  "mimeTypes": ["text/x-example"],
  "shebangPatterns": ["example-runtime"],
  "keywords": ["record", "fn", "return"],
  "lineComment": "#",
  "blockCommentStart": "/*",
  "blockCommentEnd": "*/",
  "brackets": {"(": ")", "[": "]", "{": "}"},
  "indentWidth": 2,
  "useTabs": false,
  "indentAfter": [":"],
  "lsp": {
    "languageId": "example",
    "program": "example-language-server",
    "arguments": ["--stdio"]
  },
  "formatter": {"program": "example-format", "arguments": ["--stdin"]},
  "debugger": {"program": "example-debug-adapter", "arguments": []},
  "build": {"program": "example-build", "arguments": ["{file}"]},
  "run": {"program": "example", "arguments": ["{file}"]}
}
```

External tools receive argument arrays (never a shell command string). A
formatter reads source text from stdin and returns formatted text on stdout.
The editor's built-in syntax backend is incremental per text block and provides
lexical highlighting as a fallback. Full grammar parsing via Tree-sitter is a
separate backend integration; language packages can be extended for it without
coupling the editor widget to a grammar implementation.
