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
| `abtest.js` | `ac0f6253fc3fd0e31516af99725c4a41424266de1b08058a0a61ce794eeddd2c` | first-party | |
| `export.js` | `cdc472f5f01fee9973139fc8eb8e0825bc7ee447787691c3294a64d97f66bfc1` | first-party | |
| `heartbeat-worker.js` | `1d94fa20e06532d653ed8719c9e450278b21b5de175a417cca97b870494e1174` | first-party | |
| `heartbeat.js` | `7061e20b127da1591a12c6ab952906d8f9c16fe27ae11b04f6339c418e397194` | first-party | |
| `mock-board.js` | `6b66c76718dbb6aeeb3ea32b27487cbfd990ab2f4a42ef0967021b1fceaf8580` | first-party | |
| `motion-plot.js` | `9a7c963c3c90c80f50dcfc19e4ada352d3b267d9650eee495502b0b2b277b21e` | first-party | |
| `motion.js` | `4661287e3c6b93144d8156d9d851e702cad5f9bde59c4c9e99dc85fa1ebf38c3` | first-party | |
| `pollrate.js` | `603fa08bc8aea7247654ec020ccbb78fc6ceefac83f9e9c3c6449713c1a244c2` | first-party | |
| `protocol.js` | `97564dd9090225991c0f35e1cd3d3857fd925ee2b01ff60cb116855d4d2a5802` | first-party | |
| `stats.js` | `9b36a700c5b22922379750222eb3ee06266c75b7c3b1bd7931f4d034ba9366ca` | first-party | |
| `ui.js` | `af92876b73b02481c00dfeaa66af4614d814d89fb4b971390eec1df22b4e4327` | first-party | |
| `upload.js` | `4dee3bbcf916b1457a89a5bfc086ed1128ed526abfcee94837f6051af8e06aa1` | first-party | |
