# A Neutrino-Web-UI extension in 10 minutes

*Deutsche Fassung: [README.de.md](README.de.md)*

The Neutrino-Web-UI loads extensions automatically from this directory.
An extension is **a folder with a manifest** — no patching of core
pages, no build required.

## 1. Create a folder

On the box (webroot, e.g. `/share/tuxbox/neutrino/httpd/`):

```
extensions/
└── my-extension/
    ├── manifest.json
    └── index.html
```

## 2. Write the manifest (`manifest.json`)

```json
{
	"name": "My Extension",
	"version": "1.0",
	"area": "system",
	"entry": "index.html",
	"description": "Short subtitle for the manager"
}
```

| Field | Meaning |
|------|-----------|
| `name` | Display name (its entry in the navigation, the manager) |
| `version` | free-form, shown in the manager |
| `area` | The area of the navigation its page joins: `now`, `channels`, `epg`, `timers`, `recordings`, `files` or `system`; the page then stands among that area's pages. Without one, or with a name not in this list, it joins `system` |
| `slot` | optional, for the other places: `nav` (an area of its own), `dashboard` (a card on the dashboard), `page` (reached by its address alone). `tools`, which the extensions of the Tools page named, means the same as leaving it out: the page goes into its area |
| `entry` | Entry file relative to the extension folder |
| `entry_js` | optional: runtime script, loaded on every modern page (see below) |
| `description` | optional subtitle |
| `icon` | optional: a monochrome SVG in the folder (e.g. `icon.svg`), drawn in the text colour for an extension with an area of its own, in the phone's tab bar list; a star without it |
| `settings` | optional: own category under Settings (see below) |
| `scripts` | optional: the shell scripts the box runs for it, by name without `.sh` (see the packaging contract) |
| `default` | optional: `"on"` switches the extension on as long as the settings say nothing about it; the user's own switch wins. Meant for an extension that takes the place of a page the interface had, so an update does not take that page away; leave it out otherwise |

At least one of `entry`, `entry_js` or `settings.sections` must be
present, otherwise the manifest is ignored.

### Optional: own settings category (`settings`)

An enabled extension with a `settings` block gets its own category in
the settings sidebar. Fields are declarative (same schema as the core
registry) and are loaded, diffed and saved generically — no custom JS
needed:

```json
"settings": {
	"label": "My Extension",
	"config": "webui",
	"sections": [
		{ "title": "Section", "fields": [
			{ "key": "my_option", "label": "Option", "type": "text" },
			{ "key": "my_switch", "label": "Switch", "type": "bool01" },
			{ "type": "action", "id": "my-button", "label": "Action",
			  "button": "Go",
			  "api": { "script": "my-action", "args": ["run"] },
			  "success": "Done" }
		] }
	]
}
```

| Field | Meaning |
|------|-----------|
| `label` | Category name in the sidebar (default: `name`) |
| `config` | Where `key` fields are kept: `webui` (default, the web interface's own `webui.conf`), `nhttpd` (the web server), or `settings/<section>` (one section of the box's settings: `GET /api/v1/settings/sections` names them, a key is a setting's id there) |
| `sections[].fields[]` | Field types `text`, `number`, `select`, `bool`, `bool01`, `password`, `info`, `action` |

`key` fields are persisted in the chosen config file. An `action`
field runs one of the extension's own scripts: `api.script` names it
as the manifest's `scripts` list does (`"scripts": ["my-action"]` for
the example), `api.args` is the list of its arguments, each reaching
the script as one and none beginning with a dash. It goes over
`POST /api/v1/webui/extensions/<folder>/scripts/<name>`; without a
`success` text the script's output is shown as toast feedback.

### Optional: own language pack (`languages/`)

An extension can localize itself — flat JSON dictionaries per language,
named by the language's code (`en`, `de`, the code
`GET /api/v1/webui/language` names):

```
my-extension/
├── manifest.json
├── index.html
└── languages/
    ├── en.json
    └── de.json
```

```json
{
	"manifest.name": "My Extension",
	"manifest.description": "Subtitle in the manager",
	"settings.greeting": "Greeting text",
	"page.title": "Hello!"
}
```

- **Reserved keys** `manifest.name` / `manifest.description` translate
  name and subtitle wherever the extension attaches
  (navigation, dashboard card, manager).
- **Manifest strings** (settings `label`, section `title`, field
  `label`, `button`, `success`) are translated when their value starts
  with `L:`: `"label": "L:settings.greeting"` → key `settings.greeting`
  from the language pack. Values without `L:` stay literals.
- **On your own pages**: at init `await webuiExtLangLoad('<folder>')`,
  then `webuiExtL('<folder>', 'page.title', 'Hello!')` — the third
  parameter is the English fallback, which also lives inline in the
  markup. Only the active language is fetched (no second fetch of
  English).
- **A page marked like the interface's own**: a page that marks its texts
  with `data-l`, `data-l-title`, `data-l-placeholder` or
  `data-l-aria-label` and asks `webuiL(key, 'English')` in its scripts
  loads `/js/webui-i18n.js` and calls `await webuiExtTexts('<folder>')`
  before it shows anything built from texts: the pack is laid beside the
  interface's texts and the marked texts are set again. A key the
  interface has stays the interface's, so give yours a prefix of your
  own.
- Always keep English + German in step; identical keysets.


### Optional: runtime script (`entry_js`)

For every *enabled* extension whose manifest names an `entry_js` file,
every modern page loads
`<script src="/extensions/<folder>/<entry_js>?v=<version>">` —
independent of the `slot` (the slot only governs UI links; a manifest
with *only* `entry_js` is valid). Scripts are injected in alphabetical
folder order with `async=false`, so execution order is deterministic.
There is **no timing guarantee** relative to page code: register hooks,
don't poll.

The primary hook is the **remote control skin renderer** — a
hardware-specific layout for the on-screen remote:

```js
// skin.js — manifest: { "name": "…", "version": "1.0", "entry_js": "skin.js" }
webuiRegisterRemoteRenderer(function (opts) {
	return '<div class="webui-remote" id="' + opts.id +
		'" data-rc-onkey="' + opts.onKey + '">' +
		'<button type="button" class="webui-rc-btn" ' +
			'onclick="' + opts.onKey + "('KEY_OK')\">OK</button>" +
		'</div>';
});
```

Contract:

- Return a single root element with `id=opts.id` and
  `data-rc-onkey=opts.onKey`; `opts.onKey` is the **name** of a global
  function taking a `KEY_*` string.
- Valid key names come from the generated `rcsim.h` table (source:
  `src/driver/rcinput.h`); note **`KEY_TIME`** (not `KEY_TIMER`),
  `KEY_FAVORITES`, and **`KEY_HOME`** for Exit: the table has no
  `KEY_EXIT`, and the box refuses a name it does not have.
- Use real `<button type="button">` elements; icon-only keys need
  `aria-label`, inline SVGs `aria-hidden="true"`. Buttons opt into
  auto-repeat and press feedback via `data-rc-repeat="1"` +
  `data-rc-key="KEY_…"`.
- Never set `WEBUI_CONFIG.remoteRenderer` directly —
  `webuiRegisterRemoteRenderer()` also re-renders instances that were
  built before the script loaded (open modals stay open). If two skins
  are active, the alphabetically later folder wins (with a console
  warning).

## 3. Write the page (`index.html`)

Key points:

- Embed the Neutrino-Web-UI header/nav:
  `<div class="webui-header-wrapper" data-page="ext-<folder>"></div>` +
  `<script src="/js/webui-header.js"></script>` — the script builds the
  header into that element on its own, with the extension's area marked
  and the page among that area's pages (its own area for `slot: "nav"`).
  Do not call
  `webuiInitHeader()` as well: it would put a second header on the
  page.
- Styling: link Pico CSS + `/css/webui.css` — use the ready-made classes
  (`webui-card`, `webui-form-row`, `webui-btn`).
- Extensions bring no favicon of their own; they use the interface's, with
  the same two lines in the `<head>` as every page of it:
  `<link rel="icon" href="/favicon/favicon.ico">` and
  `<link rel="apple-touch-icon" href="/favicon/apple-touch-icon.png">`.
- Apply the theme **before** those stylesheets, otherwise the page paints
  in one theme first and then jumps to the other. Light or dark is the
  device's setting until somebody picks one with the header's toggle,
  which keeps that choice under `webui-mode` (from the keys before it,
  only a kept `light` counts):
  ```html
  <script>
  try { var m = localStorage.getItem('webui-mode'); if (m !== 'light' && m !== 'dark') m = (localStorage.getItem('webui-theme') || localStorage.getItem('yweb-theme')) === 'light' || matchMedia('(prefers-color-scheme: light)').matches ? 'light' : 'dark'; document.documentElement.setAttribute('data-theme', m); } catch (e) {}
  </script>
  ```
- **Talk to the box only through `/api/v1/`**, with the helper from
  `<script src="/js/webui-v1.js"></script>`:
  `var info = await webuiV1('GET', '/system/info');` — it signs in
  again on a stale session and throws an `Error` carrying the refusal's
  `code`. A change it sends that the box takes long to answer shows a
  bar at the top of the page and a spinner on the button whose click
  sent it; a wait made of more than one request is marked with
  `var done = webuiWaitBegin(webuiWaitButton());` … `done();` from the
  header script, called in the click handler before its first `await`
  (afterwards no button counts as clicked). Every route is described in
  the box's own document, `/api/openapi.json`, which matches that box's
  version, and for the main branch in the API documentation at
  https://tuxbox-neutrino.github.io/neutrino/. The interface links both:
  the About window shows both, the side bar and "More" the documentation.
  The old `/control/` routes are not part of this contract.
- **Tell the user why** with `webuiToastError(prefix, e)` from the header
  script: it names the refusal in the page's language (`webuiErrText(e)`
  returns that text for a message of your own) and says nothing when the
  user cancelled the sign-in the refusal asked for. `webuiShowToast(text,
  kind)` says anything else: `'ok'` (done, the default), `'note'` (worth
  knowing, nothing went wrong), `'warn'` (not done, or not yet), `'error'`.
- **Stay current** (should): what the page shows of the box has a source,
  an event while the event stream is open, else a read while the page is
  shown, else a button. Open the stream with `webuiV1Events({name: fn})`
  and keep each part current with `webuiFollow({reread, events, every})`
  from the same script: it makes the part's first read itself, once the
  stream has opened or been refused, on a page that opens none at most a
  second after it loaded (`first: false` leaves that read to the page,
  which then makes it after `webuiV1Events`), reads again exactly once
  when the stream comes back after a refusal, a failure or the page being
  hidden, and without a stream when the page comes into view and every
  `every` ms; while the part's last read failed (it resolved `false` or
  threw), every `every` ms with a stream too, until one answers. A read
  the box refuses for good, or a sign-in the user declined, is better not
  reported as failed. While a read of the part is under way, the timer
  starts no other; one that has not answered within 10 s counts as
  failed. It opens no stream of its own, so a page that needs none holds
  none of the box's few places. A hidden page lets its
  stream go at once; a box that answers the stream with 501 carries none,
  and the page lives on its reads until it is loaded again. An action whose
  result the page shows as the box's state says it is done when the box
  confirms it (an event or a read), not on a 202, which only says the box
  took it on; one whose target is gone already counts as done, by the
  refusal's `code` (`no-such-timer`, `no-such-recording`), not by a 404
  alone.

## 4. Enable

Settings → **Extensions**: the new extension shows up automatically in
the list → enable the switch, optionally change its place (an area, an
area of its own, a card on the dashboard, its address only) → save →
reload the page.

Technically the switch lives in `webui.conf`
(`ext_<foldername>_enabled=1` or `0`, optionally
`ext_<foldername>_area=...` and `ext_<foldername>_slot=...`). Where it
says nothing, the manifest's
`default` decides: `"on"` is on, anything else off. The manager writes
area and slot only for a place other than the manifest's own, so an
update that gives an extension a new place moves it for everybody who
left it where it was.

## 5. Install / update / uninstall (manager)

Settings → **Extensions** also manages the lifecycle
(backend: `/api/v1/webui/extensions`; the box itself never downloads
anything):

- **Install from the signed index**: "Load list" in the install
  dialog. The browser loads the index and its signature, uploads the
  index, and the box checks the signature
  (`POST /api/v1/webui/extension-index`) before anything of it is
  shown. Installing an entry loads its archive in the browser and
  uploads it with the index again; the box installs it only if the
  index offers that folder name with the archive's SHA-256.
- **Install an archive file**: upload a `tar.gz`; it is **not signed**,
  so the page asks first, and the box takes it only with that consent
  (`"unsigned": true`). An archive found elsewhere on the web is
  downloaded and installed this way.
- **Check for updates**: explicit button; the box checks the index as
  above and the page compares the versions with the installed ones.
  An update installs the index's archive under the same folder name;
  all config keys (enable, area, slot and extension settings) survive.
- **Uninstall**: row button with confirmation. Removes the extension
  folder with its scripts, and the copies an earlier version of the
  manager left in `<webroot>/scripts/`, each only where it is still the
  copy it installed; the `ext_<folder>_*` config keys are taken out.

### The signed index

The index lives at `ext_index_url` in `webui.conf` (default: the
`tuxbox-neutrino/neutrino-webui-ext` repository), its signature beside it
as `<index-url>.sig`. The browser loads the index, the signature and
the archive an entry names, so each of these addresses has to let a web
page read it (the server answers with `Access-Control-Allow-Origin`).
GitHub raw files and GitHub Pages do; a download from a GitHub release
does not, so the index repository keeps the archives it offers itself.

```json
{
	"format": 1,
	"extensions": [
		{ "id": "my-extension", "name": "My Extension", "version": "1.2.0",
		  "url": "https://raw.githubusercontent.com/tuxbox-neutrino/neutrino-webui-ext/HEAD/archives/my-extension-1.2.0.tar.gz",
		  "sha256": "<64 hex digits of that archive>",
		  "description": "Short subtitle" }
	]
}
```

`id` is the folder name (once per index), `url` an https address a
page may read (see above), `version` letters, digits, dots, pluses and
dashes, the version the archive's manifest gives: the manager compares
it with the version of the installed manifest, number by number between
the dots, so an entry whose version compares higher than its archive's
would offer the same update again after it was installed.
`name` and `description` are optional. The signature is Ed25519 over
the file's bytes as published, in base64. The public key is part of
the image, as PEM in `<datadir>/tuxbox/neutrino/webui-index.pub`; the
private key stays with whoever signs the index and belongs in no
repository. An image without the key installs from no index.

```sh
openssl genpkey -algorithm ed25519 -out index-key.pem       # private, keep it secret
openssl pkey -in index-key.pem -pubout -out webui-index.pub  # public, into the image
sha256sum my-extension.tar.gz                                # the entry's sha256
openssl pkeyutl -sign -rawin -inkey index-key.pem -in index.json | base64 -w0 > index.json.sig
```

### Packaging contract (`<folder>.tar.gz`)

- The archive contains **exactly one top-level folder**; its name is
  the extension key (`^[a-zA-Z0-9][a-zA-Z0-9_-]*$`) and it must
  contain `manifest.json`.
- Only directories and regular files: no links, no devices, no name
  that is absolute, climbs with `..` or is longer than 1024 bytes, 255
  for each folder or file in it; at most 16 MiB packed, 2000 names and
  64 MiB unpacked. A compressed archive that is cut short or does not
  fit its check sum is refused.
- It unpacks to `<webroot>/extensions/<folder>/`, files readable by
  all (0644), directories 0755.
- The index repository keeps the archive of each version as
  `archives/<folder>-<version>.tar.gz` and never changes it, as its
  SHA-256 stands in the index: a change to the extension gets a new
  version. An update keeps the folder name: the manager names the
  extension it updates (`"dir"` in `POST /api/v1/webui/extensions`),
  and the box refuses an archive that holds another one.
- The shell scripts the box runs for it are the ones `manifest.json`
  names under `scripts`: a list of at most 64 names of letters, digits,
  dots, dashes and underscores, not beginning with a dash or a dot;
  each has to be the regular file `<folder>/scripts/<name>.sh` in the
  archive, or the install is refused. These and no other file are made
  executable (0755). They stay in the folder and run from there over
  `POST /api/v1/webui/extensions/<folder>/scripts/<name>` (system level,
  the arguments as a JSON list, no shell, at most 10 seconds and 64 KiB
  of output); nothing is copied to `<webroot>/scripts/`, so a name only
  has to be unique within the extension.
- Scripts run **verbatim**: nothing in an extension is rewritten when
  it is installed, so a script finds the extension's own files from
  its own path:
  ```sh
  SCRIPTDIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
  EXTDIR=$(dirname -- "$SCRIPTDIR")
  ```
- An archive to install as a file is made like this, run in the
  extension's folder; the archive is then in `/tmp/stage`. The index
  repository packs its archives with `tools/build-index.py`:

```sh
mkdir -p /tmp/stage/<folder> && \
rsync -a --delete-excluded --exclude .git --exclude .github \
  --exclude '/<folder>.tar.gz' ./ /tmp/stage/<folder>/ && \
tar -czf /tmp/stage/<folder>.tar.gz -C /tmp/stage <folder>
```

## Rules

- No dependencies on core internals — only the documented `/api/v1/`
  surface, the `webui-*` classes and helpers of the pages, and the
  script route above for actions.
- The folder name is the stable key (config keys, URL
  `/extensions/<folder>/...`) — do not change it after publication.
- Extensions are **off** by default (opt-in by the user); only one that
  takes the place of a page the interface had asks for `"default": "on"`.

## Official extensions

The extensions in this folder come with the interface and are
installed with it. The index the manager reads,
`tuxbox-neutrino/neutrino-webui-ext`, offers them as well, its archives
made from this folder: an extension that was uninstalled can be
installed again, and a new version can reach a box before the next
image. Extensions written for the script contract of the old yWeb
interface do not work with this version.
