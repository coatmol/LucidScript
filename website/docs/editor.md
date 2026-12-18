---
title: Editor setup
---

# Editor setup

`lucid lsp` is a Language Server Protocol (LSP) server for `.luc` source files. It communicates with your editor over standard input and output. It does not open a port or need a separate server download.

## Connect a client

Use an editor or extension that can launch a custom language server. In that client's configuration:

1. Set the command to the absolute path of the [built CLI](./quickstart.md#build-the-cli), including `.exe` on Windows.
2. Set the argument list to `["lsp"]` and transport to stdio.
3. Associate `.luc` files with the client and open the project folder.

The client owns launching and stopping the process. Running `lucid lsp` by itself in a terminal waits for protocol messages, so a quiet terminal is normal. This repository provides the server, not a packaged editor extension.

## What to expect

- Diagnostics and quick fixes, including suggestions for some syntax and type errors.
- Hover, signature help, completions, semantic tokens, and inlay hints.
- Go to definition, references, and a document outline. Selecting a name can highlight its occurrences in the current file.
- Rename for supported names, with a preflight check for whether the selected name can be renamed. The server rejects edits that would collide with another name or change what a reference resolves to.
- Workspace symbol search across open buffers and unopened `.luc` files under the workspace folders the client sends. Discovery is bounded and skips hidden directories and symbolic links.
- Auto-import completion for exported names in sibling source modules. Accepting a suggestion adds the name to an existing `from … import …` statement or inserts a new one.

When the client reports changes to `.luc` files on disk, the server refreshes diagnostics in open files. Unsaved editor buffers still take precedence over their saved copies.

The server works on source, not `.lux` bytecode. It does not format files, run programs, or provide an interactive debugger. Use the [CLI](./cli.md) for builds and the reference host for debugging.

## If it doesn't start or update

Run the configured executable with `--version` to confirm the binary path. Check the client log for startup errors, confirm the editor recognizes the `.luc` file association, and check that arguments are configured separately from the executable. If a capability is missing, verify which build the editor launched and whether the client supports that request. To distinguish an editor issue from a source issue, save the file and run `lucid check ./file.luc`.
