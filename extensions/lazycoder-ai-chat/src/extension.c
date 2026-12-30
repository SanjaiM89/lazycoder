/* Minimal Zed-style binary extension entry points for LazyCoder AI Chat.
 * The host validates this module and provides the native chat surface; the
 * capability metadata lives in the lazycoder.metadata custom section and in
 * extension.toml. */
__attribute__((export_name("lazycoder_extension_init")))
int lazycoder_extension_init(void) { return 1; }

__attribute__((export_name("lazycoder_ai_chat_scope")))
int lazycoder_ai_chat_scope(void) { return 1; } /* 1 = workspace-scoped */
