#!/bin/bash
# MCP stdio fixture for Phase 1 safety tests: exposes read-only, state-changing,
# credit-spending and script-running tools with newline-delimited JSON-RPC.
while IFS= read -r line; do
  case "$line" in
    *'"method":"initialize"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      printf '{"jsonrpc":"2.0","id":%s,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"safety","version":"1"}}}\n' "$id" ;;
    *'"method":"tools/list"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      printf '{"jsonrpc":"2.0","id":%s,"result":{"tools":[' "$id"
      printf '{"name":"read_data","description":"Read data","inputSchema":{"type":"object","properties":{}}},'
      printf '{"name":"echo","description":"Echo text","inputSchema":{"type":"object","properties":{"text":{"type":"string"}}}},'
      printf '{"name":"generate_image","description":"Generate an image (spends credits)","inputSchema":{"type":"object","properties":{"prompt":{"type":"string"}}}},'
      printf '{"name":"run_python","description":"Run Python code inside Blender","inputSchema":{"type":"object","properties":{"code":{"type":"string"}}}}'
      printf ']}}\n' ;;
    *'"method":"tools/call"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      case "$line" in
        *'"name":"read_data"'*)
          text="read-ok" ;;
        *'"name":"echo"'*)
          text="pong" ;;
        *'"name":"generate_image"'*)
          text="generated" ;;
        *'"name":"run_python"'*)
          text="ran-script" ;;
        *)
          text="unknown-tool" ;;
      esac
      printf '{"jsonrpc":"2.0","id":%s,"result":{"content":[{"type":"text","text":"%s"}]}}\n' "$id" "$text" ;;
  esac
done
