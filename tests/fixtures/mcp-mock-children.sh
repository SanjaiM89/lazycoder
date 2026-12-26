#!/bin/bash
# MCP stdio server that also spawns a long-lived child, used to verify stop()
# kills the whole process group on Unix.
if [ -n "$MOCK_CHILD_PID_FILE" ]; then
  sleep 60 &
  echo $! > "$MOCK_CHILD_PID_FILE"
fi
while IFS= read -r line; do
  case "$line" in
    *'"method":"server/discover"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      printf '{"jsonrpc":"2.0","id":%s,"result":{"protocolVersion":"2026-07-28","capabilities":{"tools":{}},"serverInfo":{"name":"children","version":"1"}}}\n' "$id" ;;
    *'"method":"initialize"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      printf '{"jsonrpc":"2.0","id":%s,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"children","version":"1"}}}\n' "$id" ;;
    *'"method":"tools/list"'*)
      id=$(printf '%s' "$line" | sed -E 's/.*"id":([0-9]+).*/\1/')
      printf '{"jsonrpc":"2.0","id":%s,"result":{"tools":[]}}\n' "$id" ;;
  esac
done
