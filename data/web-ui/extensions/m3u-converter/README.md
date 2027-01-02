# m3u Converter – playlists to WebTV XML

*Deutsche Fassung: [README.de.md](README.de.md)*

`m3u-converter` turns m3u playlists (`#EXTINF`) into Neutrino's WebTV
XML format (`webtv_usr.xml`). The conversion runs entirely in the
browser; the result can be downloaded or saved straight to the box,
into the directory the box keeps its own web TV lists in (the one
`GET /api/v1/channels/sources` names), through `PUT /api/v1/storage/file`.
A file of the same name there is replaced only on a yes. Where asked,
the saved file also joins the WebTV sources
(`PUT /api/v1/channels/sources/webtv`), and the box reads its channel
lists again.

It is off until it is switched on under Settings → Extensions; it then
shows as a tile under Tools.

## Layout

```
m3u-converter/
├── manifest.json           # name, version, slot, entry, icon
├── m3u-convert.html        # the page
├── m3u-convert.js          # the converter, in the browser
├── icon.svg
├── languages/en.json, de.json
├── README.md / README.de.md
└── LICENSE                 # GPL-2.0 (same as Neutrino)
```

Its texts are in `languages/`; the page marks them as the interface's
pages do and takes the pack into the page's own texts
(`webuiExtTexts('m3u-converter')`).

## Release

```sh
mkdir -p /tmp/stage/m3u-converter && \
rsync -a --delete-excluded --exclude .git --exclude .github \
  --exclude '/m3u-converter.tar.gz' ./ /tmp/stage/m3u-converter/ && \
tar -czf /tmp/stage/m3u-converter.tar.gz -C /tmp/stage m3u-converter
```
