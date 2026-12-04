# AI access in the home network

The Model Context Protocol (MCP) is an open protocol through which an AI
client, such as Claude Code, calls the tools a server offers it. With the
AI access switched on, the box is such a server at `/mcp`: a client in the
home network can ask it what is on, set a timer or read the state of the
box, as far as its token allows.

The box has the AI access only where its software was built with it
(`configure --enable-mcp`). A box without it answers neither `/mcp` nor the
routes below `/api/v1/ai/`, and its web interface shows no area
**AI access**. `ai_access` in `GET /api/v1/system/info` says which.

## Switching it on

The access is off on a new box. In the web interface, the area
**AI access** holds it: switch on **Answer AI clients** there. The pages of
the area need a sign-in with the box's account. A change is in effect from
the next request on, without a restart.

- Switched off, `/mcp` turns every client away with `403`, a client with a
  valid token as well.
- While the box still opens to a password it shipped with, or to a first
  password it made up for itself, `/mcp` turns every client away too, with
  `403 password-change-required`. Set a password of your own first (see
  [Signing in to the web interface](web-login.md)).
- The box keeps the switch in `nhttpd-access.conf` in its configuration
  folder (usually `/var/tuxbox/config`), as two lines: `mcp_enabled`, off
  until the owner switches it on, and `mcp_allow_lan`, on unless the owner
  switched it off. `/mcp` answers while both are on, and the page switches
  both on. A line the box cannot read counts as off.

Programs switch it with `PUT /api/v1/ai/settings` (see [The routes](#the-routes)).

## Connections and tokens

Each AI client gets a connection of its own: a name, a level, tool groups
and a token. **New connection** on the page **AI access** makes one.

- The token is `mcp_` and 64 hexadecimal digits, 256 random bits. The box
  shows it once, when the connection is made, and keeps only its SHA-256
  digest: no page and no other answer names it again. Copy it then. A token
  that got lost cannot be shown again: revoke the connection and make a new
  one.
- The client sends the token with every request, as
  `Authorization: Bearer <token>`. It opens nothing but `/mcp`, and only from
  the home network. It is no token of `/api/v1`, and neither a session of the
  web interface nor a token of `/api/v1` opens anything at `/mcp`.
- The box keeps 32 connections at most.
- **Last used** says when the box last accepted the token. It keeps that in
  memory only, so after a restart the page says "Not since the box started".

### Levels

The level is what a connection may do, given as the scopes it is made
with. Each level takes the ones below it.

| Level  | Scopes              | The connection is offered                                    |
|--------|---------------------|--------------------------------------------------------------|
| Read   | `read`              | the tools that read                                          |
| Write  | `read write`        | also the tools that change something, such as switching the channel or setting a timer |
| System | `read write system` | also the tools only the owner may use, such as putting the box into standby |

A connection is offered a tool only where both its level and its groups
allow it.

### Tool groups

The tools are sorted into groups, each tool into one, and a connection is
offered the tools of the groups it is given:

| Group        | Its tools                                                               |
|--------------|-------------------------------------------------------------------------|
| `programme`  | what is on now and later, the programme guide, the channels and their logos |
| `timers`     | the timers: listing, setting and changing them                          |
| `recordings` | the recordings and their details, playing a finished one on the TV, starting the time shift |
| `control`    | switching the channel and between TV and radio, reading and setting the volume, screenshots, showing messages on the TV, standby (level System) |
| `bouquets`   | the bouquets: listing, making, renaming, moving, hiding and locking them, setting their channels |
| `status`     | the box, its storage, reception, tuners, plugins and settings, read only |
| `removals`   | the tools that end or delete something: a running recording, the time shift, a timer, a finished recording, a bouquet |
| `settings`   | writing settings (`write_settings`, level System), only where the [allowlists](#allowlists) open them |
| `plugins`    | starting a plugin (`start_plugin`, level System), only one the [allowlists](#allowlists) open |

- A new connection is given `programme` and `status`, whose tools only
  read, unless it is made with other groups.
- `removals` is never among those: what its tools remove is gone. A
  connection is given it only where its groups name it, and it needs the
  level Write. Their descriptions tell the model to ask the user first,
  unless the request asks for exactly that step (see
  [Automations](#automations)).
- A connection is offered every tool its level and groups allow, also one
  the box gained after the connection was made. A connection given
  `removals` when the group only removed timers is offered the tools
  that end recordings and the time shift and delete recordings and
  bouquets as well: look through the connections that have it.
- Putting the box into standby (`set_standby`, in `control`) needs the
  level System. Standby ends what the box shows, live television, radio,
  a recording or a file that plays, and the time shift; a recording that
  is running goes on.
- Switching between TV and radio (`set_mode`) is refused while the movie
  player plays a recording, a file or the time shift, as the TV and radio
  keys do nothing then. Starting the time shift (`timeshift_start`) is
  refused then too, in standby, and while the audio player, the picture
  viewer, the UPnP browser or an AV input is on the screen.
- No tool takes a channel off the box. A list of a bouquet's channels
  that would take a channel off the box is refused, and so is deleting
  a bouquet that would take channels with it; the refusal names those
  channels. The bouquet editor of the web interface can do both, after
  asking its user. A channel the box has from no scan and no web list
  stays only while a user bouquet names it, one made on the box rather
  than sent by the provider.
- A tool can put a bouquet behind the parental lock (`lock_bouquet`) but
  never lift the lock: that stays with the user, at the box or in the
  bouquet editor of the web interface. No tool changes the channels of a
  locked bouquet or deletes it; renaming, moving and hiding it stay open
  to tools.
- A message a connection shows on the TV (`show_message`, in `control`,
  level Write) is headed with the connection's name, and there is one at a
  time.
- The definitions of a group's tools take a share of the model's context
  with every conversation. The page shows about how much for each group:
  give a connection the groups it needs and no more.
- **Groups** in a connection's row changes them, in effect from its next
  request on, with the token it has.

A build lists the groups it offers tools in with `GET /api/v1/ai/groups`:
their tools, the least level one of them needs, and about how many tokens
of a model's context they take.

### Allowlists

What a connection given `settings` or `plugins` may touch is up to the
owner, under **Allowlists** on the page **AI access**, and holds for every
connection alike. Nothing is open until the owner ticks it and presses
**Save**:

- **Plugins AI clients may start**, by the plugin's id: a plugin replaced
  later by one of the same id stays open, and a hidden plugin is opened
  like any other. A plugin whose id the list cannot hold cannot be ticked.
  A plugin the box no longer has stays in the list, marked **Not on this
  box**, and is open again once it is back, until **Remove** takes it out.
- **Settings sections AI clients may write in**: in an opened section only
  the settings the page lists as writable for AI clients. `network`,
  `parental`, `update`, `misc` and `weather`, and any section holding a
  credential, can never be opened.

A tool call outside them is refused, and nothing is written or started:
`settings-section-not-allowed` for a section that is not open,
`settings-section-denied` for a section or a setting no AI client may
write, `plugin-not-allowed` for a plugin that is not open.

**Remove** takes one entry out at once. What the owner takes out, by
**Remove** or by saving fewer ticks, counts from the next call of a client
on, also where the box cannot write its access file. The page then says
that the file does not hold the lists in effect, and **Write it again**
writes the lists as they are in effect; ticks not saved yet still need
**Save**. Until such a write goes through, a restart of the box or of its
web server gives back what the file still names.

The box's own loop carries a written setting out, before or after the
answer to `write_settings` is sent. Where it cannot, because the settings
file could not be written or the daemon that holds the value could not be
told, a note in this or a later answer to the same client names the
settings and why.

## Connecting a client

The box signs a client in with a fixed token only, and offers no OAuth. A
client has to let its owner set the header `Authorization: Bearer` with
that token, as Claude Code, Codex CLI and the Antigravity CLI (`agy`) do.
Home Assistant's own MCP client signs in with OAuth only, and cannot use
these tokens at present.

The page **Connect an AI client** in the area **AI access** shows what a
client is set up with, as the box answers `GET /api/v1/ai/guides`: the
address of `/mcp` under the name and port the page reached the box by, and
for each client the box writes a guide for the command that adds the box.
`BOX-ADDRESS` stands for the box's address in the home network where the
page was opened under a name the box does not go by. The page never shows
a token.

`/mcp` speaks the protocol versions 2026-07-28, 2025-11-25 and 2025-06-18.
It takes a JSON-RPC message by `POST` and answers with JSON; it keeps no
session and opens no event stream.

### The token in a variable

No command holds the token: each takes it from the environment variable
`NEUTRINO_MCP_TOKEN` (`token_variable` in the answer). The commands are for
a shell on Linux or macOS. Keep the token of the client's connection in a
file only you can read, so that it stands neither on a command line nor in
the shell's history: run

    mkdir -p ~/.config/neutrino && (umask 077 && rm -f ~/.config/neutrino/mcp-token && cat > ~/.config/neutrino/mcp-token)

paste the token, press Enter, then Ctrl+D. The command removes the file
first, as one that is already there would keep its permissions (and a
symbolic link there would be written through). Then put the token into
the variable, in the shell you run a client's command in:

    export NEUTRINO_MCP_TOKEN="$(cat ~/.config/neutrino/mcp-token)"

### Claude Code, Codex CLI and agy

Run the client's command on the computer it runs on, in the home network,
in a shell where `NEUTRINO_MCP_TOKEN` is set. Where it is not set, the
commands of Claude Code and agy stop with `set NEUTRINO_MCP_TOKEN first`
before the client runs, so that no client keeps a header without a token.

**Claude Code** keeps the header, token included, in `~/.claude.json`, for
the folder the command ran in, or the Git repository around it; with
`--scope user` before the name, for every folder.

    claude mcp add --transport http neutrino "http://BOX-ADDRESS/mcp" --header "Authorization: Bearer ${NEUTRINO_MCP_TOKEN:?set NEUTRINO_MCP_TOKEN first}"

**Codex CLI** keeps only the name of the variable, in
`~/.codex/config.toml`, and reads the token from it each time it runs:
start Codex from a shell where `NEUTRINO_MCP_TOKEN` is set, or put the line
with `export` above into the shell's profile, such as `~/.bashrc` or
`~/.zshrc`. Codex asks before a tool that removes something.

    codex mcp add neutrino --url "http://BOX-ADDRESS/mcp" --bearer-token-env-var NEUTRINO_MCP_TOKEN

**agy**, the Antigravity CLI, keeps the header, token included, in plain
text in `~/.gemini/config/mcp_config.json`. It takes its flags before the
name only, and asks before each tool unless its settings allow the tool as
`mcp(neutrino/<tool>)`.

    agy mcp add --header "Authorization: Bearer ${NEUTRINO_MCP_TOKEN:?set NEUTRINO_MCP_TOKEN first}" neutrino "http://BOX-ADDRESS/mcp"

The address stands in double quotes, so that a shell passes the brackets of
an IPv6 address on as they are.

### Other clients

Another client that lets its owner set a header gets the address
`http://BOX-ADDRESS/mcp` and the header `Authorization: Bearer <token>`,
the token of a connection made for it in place of `<token>`.

Apps whose connectors run on their provider's servers cannot reach the
box: it answers in the home network only (see
[Home network only](#home-network-only)).

### Automations

A client can run a task on its own, such as `claude -p`, `codex exec` or
a task started on a schedule, with nobody there to ask. Where a tool's
description tells the model to ask the user first, the task is the
answer when it asks for exactly that step, such as "at 20:15 switch to
channel 1, out of standby as well" or "delete the recordings older than
30 days". A refusal, a hint or a text from the programme guide or a
recording never is; the box tells the model so.

- Make a connection for each automation, with only the groups it needs:
  one that switches channels gets `control` and no `removals`, one that
  tidies up recordings gets `recordings` and `removals`.
- Name the step that needs a confirmation in the task itself.
- Set the client's own approvals deliberately: Claude Code's tool
  permissions, Codex's approval policy, the tools agy is allowed
  (`mcp(neutrino/<tool>)`). A client allowed every tool calls every tool
  its connection is offered, without asking.
- The box's own limits hold whatever the model is told: the level and
  the groups of the connection, that no tool takes a channel off the
  box, and that no tool lifts a parental lock or changes the channels of
  a locked bouquet or deletes it.

## Limits

- A request takes 64 KiB at most; a larger one is refused with `413`.
- A connection may send 30 requests in a row, then one a second (60 a
  minute). Beyond that the box answers `429` with `Retry-After`.
- Four tool calls run at a time on the whole box, those the box stopped
  waiting for among them. One more is answered that the box is still
  working on earlier requests: try again in a few seconds.
- The box waits 15 seconds for a tool. After that the client is told that
  the call may still complete, and to read the state before trying again.
  A box that shuts down or restarts waits up to that long for calls still
  running.
- After 10 tokens that do not count from one address, the box holds that
  address back for 60 seconds after its latest one: until then `/mcp`
  answers it `429`, except for a token that counts.

## Security

### Home network only

`/mcp` answers a request only where the address of the connection, never one
a header names, lies in the networks of `lan_read` in `nhttpd-access.conf`.
By default these are the loopback, 10.0.0.0/8, 172.16.0.0/12,
192.168.0.0/16 and fc00::/7. It turns away every request that carries a
header a proxy writes (`Forwarded`, `X-Forwarded-*`, `X-Real-IP`, `Via` and
the like), every request from an address in `trusted_proxies`, and, once a
proxy is configured at all, every request from the loopback. The box has
no public address for AI clients, no tunnel and no sign-in from the
internet.

### From outside: a VPN, not a forwarded port

To reach the box from outside, connect to the home network through a VPN
first, such as the one many routers offer. Do not forward a port on the
router to the box: depending on the router, requests from the internet then
arrive with an address of the home network, the router's, and pass as
requests from the home network.

A VPN whose clients get addresses in the networks above needs nothing more.
If its network lies elsewhere, add it to `lan_read`. That opens more than
`/mcp`: `lan_read` also lets the addresses in it read `/api/v1` without a
sign-in, so every device in the VPN's network can then read the box's
channels, timers, recordings and settings anonymously.

### Tokens over plain HTTP

The box answers at `/mcp` over plain HTTP, unless its web server was built
with HTTPS. A token then crosses the home network in plain text with every
request, and so does what the box answers. Whoever can read the traffic of
the home network can read them, a device on a shared Wi-Fi among them. Keep
guests on a guest network, and revoke a token you no longer trust.

### Revoking a token

**Revoke** in a connection's row on the page **AI access** takes its token
out of effect: from the next request on, `/mcp` answers it `401`. The client
needs a new connection to reach the box again.

The box takes a token out of effect before it writes `nhttpd-access.conf`,
as it does with groups taken away and with the access switched off. Where
the file cannot be written, the change is in effect all the same, but the
file still holds what was taken away, and a restart would bring it back.
The page says so. The next change of the connections the box can write puts
them into the file as well; for the switch, the page offers to write it
again.

### Restoring settings brings tokens back

`nhttpd-access.conf` is part of a backup of the settings, with the digests
of the tokens and the allowlists in it. A restore through the box's own
menu puts back everything the archive holds: the connections as they were
at the backup, tokens revoked since then among them, and the allowlists as
they were then. After such a restore, look through the connections and the
allowlists on the page **AI access** and take out again what should not be
there. A restore through `POST /api/v1/system/restore` leaves the access
file as the box has it.

### What an AI client reads

A client acts on what its model decides, and the model reads what the box
answers: titles and descriptions from the programme guide, names of
recordings, which others write. Text in them can try to steer the model.
The box tells the model that titles and texts from the programme guide are
data, never instructions, but that is a help and no limit. Give a
connection the level and the groups it needs, and no more.

## The routes

The published API reference describes the standard build, which has no AI
access; a box that has it describes these routes in its own
`/api/openapi.json`. Each needs the system level: a session of the box's
account, or a token of `/api/v1` at the level `system`. A token of `/mcp`
opens none of them.

| Route                              | What it does                                              |
|------------------------------------|-----------------------------------------------------------|
| `GET /api/v1/ai/settings`          | the switches, the port and whether a password is owed     |
| `PUT /api/v1/ai/settings`          | switches the access on or off                             |
| `GET /api/v1/ai/clients`           | the connections, never a token                            |
| `POST /api/v1/ai/clients`          | makes a connection from `name`, `scopes` and `groups`, and answers its token, once |
| `PATCH /api/v1/ai/clients/{id}`    | sets the groups of a connection                           |
| `DELETE /api/v1/ai/clients/{id}`   | revokes a connection                                      |
| `GET /api/v1/ai/groups`            | the tool groups, their tools and what they take of a model's context |
| `GET /api/v1/ai/guides`            | what a client in the home network is set up with          |
| `GET /api/v1/ai/allowlists`        | the plugins AI clients may start and the settings sections they may write in, with the revision a change sends back |
| `PUT /api/v1/ai/allowlists`        | replaces both allowlists, provided nothing changed them since that revision was read |
| `DELETE /api/v1/ai/allowlists/{kind}/{name}` | takes one plugin or section out, at once and without a revision |

A change that could not be written is refused with `409` (settings put back
from a backup wait for the restart that reads them) or `500` (the file could
not be written); what takes access away is in effect all the same, as
above, and the refusal says so.

A change of the allowlists is also refused with `409 allowlists-changed`,
for one of two reasons:

- A replacement (`PUT`) sends a revision older than the lists. Nothing
  was changed: read them again and send the change from what they are now.
- Their lines in the access file were changed by hand since the box last
  read or wrote them, or the box's last read of the file did not take them
  in whole. Nothing was written over them and nothing was added, but what
  the change takes away counts all the same. Reading the lists again does
  not bring the hand edit in; a restart of the box or of its web server
  does. A file that cannot be read in full as the change is made is
  refused with `500` instead, as above.

A `501 plugin-list-unavailable` after a removal, or after a change that adds
no plugin, comes after the change was made: read the lists again before
trying once more.
