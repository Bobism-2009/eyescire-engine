# Extensions

Extensions are native DLLs in `extensions/<id>/`, with hooks `ext_init`,
`ext_editor`, `ext_update` and `ext_shutdown` (see `examples/ext_hello.nxa`).

- **Installing:** use Settings > Extensions > Install DLL. **New Extension**
  creates a local starter project and builds it.
- **Permissions:** installed DLLs start **Sandboxed**, which blocks the
  engine's process, DLL-loading and out-of-project file APIs. **Full**
  removes those blocks.
- **This is not a security boundary.** The sandbox only gates calls into
  the engine API. An extension is native code in the editor process and can
  call Windows directly. Only install extensions you trust.
