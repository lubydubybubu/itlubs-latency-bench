# lib/ — served scripts and their SHA-256

Every script the page serves from `lib/` is listed here with the SHA-256 of the exact file. The site sync copies
only listed files whose hash matches, first-party files included. `web/benchmark/test/sync-rules.test.mjs` (CI job
`web-test`) fails when a `lib/*.js` has no entry, its hash differs, or an entry has no file, so update this table
in the same commit as any change to a lib file:

```sh
sha256sum web/benchmark/lib/*.js
```

All files are first-party (written for this repository, same license as the repository); nothing is copied from
third-party projects. No external URLs, no inline scripts, no `.mjs` in `lib/`.

| file | sha256 | origin | notes |
| --- | --- | --- | --- |
| `abtest.js` | `12c2dd7ff13ae20687f7698ad86d8ae1e7a20610d9e0ef9a65e3f6a9e45e1cb3` | first-party | |
| `export.js` | `45297e5ad08744663a2848409b2bd60581bcff209a6cb2221a7b0f19c612a4c2` | first-party | |
| `heartbeat-worker.js` | `1d94fa20e06532d653ed8719c9e450278b21b5de175a417cca97b870494e1174` | first-party | |
| `heartbeat.js` | `7061e20b127da1591a12c6ab952906d8f9c16fe27ae11b04f6339c418e397194` | first-party | |
| `mock-board.js` | `380765e490b08d251b0f933179316d6a1317d56c62835c9b37056222484dc42c` | first-party | |
| `motion-plot.js` | `4648dae34d6714b22c93d4da8534ecd79a3dea333bc49d1250c41235b42b9917` | first-party | |
| `motion.js` | `859baf64ce63796023ad4e8bb39b6e750076ae6417533db3957da95639294b10` | first-party | |
| `pollrate.js` | `52c28eeda88cb8dfd1cc3efa810553c4c1784f8aad3417857775513385f47447` | first-party | |
| `protocol.js` | `2a6e325c28eb5253fb364e5e743a71c1fa4b629098037ae37426d55a4b637bd6` | first-party | |
| `stats.js` | `bfb923dbc48f32708550d4a58c8ccfe7184b73eeff79870e5f91d1a5dcebb68a` | first-party | |
| `ui.js` | `5d3d7a6c15f56be0c0ab302764bfc4f050bda3507baa095de560a923490f74c8` | first-party | |
| `upload.js` | `4dee3bbcf916b1457a89a5bfc086ed1128ed526abfcee94837f6051af8e06aa1` | first-party | |
