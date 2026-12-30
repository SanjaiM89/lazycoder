/* LazyCoder Zed-style binary extension entry points.
 * Declarative language, snippet, tool and language-server metadata is
 * carried in extension.toml and the lazycoder.metadata WASM section. */
__attribute__((export_name("lazycoder_extension_init")))
int lazycoder_extension_init(void) { return 1; }

__attribute__((export_name("lazycoder_extension_api")))
int lazycoder_extension_api(void) { return 1; }
