# MCP server for BareMetal1200

Lets Claude (or any MCP client) drive an A1200 running BareMetal1200 over your home network. It needs Node 18 or later
and nothing else.

On the A1200, put `trapdoor/config/network.txt` on the stick (`api=on` and `password=` at least 8 characters; `developer=on` for the log,
timing and memory calls), and plug in a network adapter.

Add it to Claude Code, giving your own password:

    claude mcp add a1200 -e A1200_HOST=a1200.local -e A1200_PASSWORD=your-password -- node /path/to/mcp/server.mjs

`a1200_checkpoint`, `a1200_revert` and `a1200_merge` work the hard drives' checkpoints, with the Amiga powered off;
`a1200_drives` shows them. Revert and merge cannot be undone.

The API is plain HTTP, so the password can be read by anyone on the network. Use it at home only.

Test: `node mcp/test.mjs`.
