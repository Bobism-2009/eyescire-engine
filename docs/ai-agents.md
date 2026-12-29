# AI agents (MCP)

The editor can be driven by AI coding agents.

- `engine.dll` listens on `127.0.0.1:47621` (override with
  `EYESCIRE_MCP_PORT`) and accepts one JSON command per line. It's polled
  once per frame on the main thread.
- The bridge runs only in the editor, which turns it on at startup with
  `eng_mcp_enable(1)`. Exported games never open the port.
- Rules for turning the bridge on:
  - The call must come from the main executable.
  - It must happen before the first `engine_pump()`, so script and
    extension DLLs, which load later, can't open it.
  - Both players call `eng_mcp_lockout()` first thing. After that, any
    attempt to enable the bridge logs a message and closes the game.
- Each request line must be a JSON object. Any other line, such as an HTTP
  request from a web page, closes the connection without running anything.
- `mcp/eyescire_mcp.py` is a dependency-free MCP server (JSON-RPC over
  stdio) that wraps the bridge. It exposes about 40 `eyescire_*` tools:
  - entities and scenes
  - scripts: read, write, and compile-check
  - projects, prefabs, assets, settings, undo/redo
  - export
  - play control, key and mouse input, frame waits, screenshots

Cursor config (`.cursor/mcp.json`):

```json
{
  "mcpServers": {
    "eyescire": {
      "command": "python",
      "args": ["mcp/eyescire_mcp.py"],
      "env": { "EYESCIRE_MCP_PORT": "47621" }
    }
  }
}
```

Start the editor first; the MCP server connects to it when it is called.
