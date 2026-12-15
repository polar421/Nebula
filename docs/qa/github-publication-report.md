# GitHub Publication Report

Date: 2026-12-15
Repository: https://github.com/polar421/Nebula
Branch: `main`
Local project: Nebula workspace (no local path published)

## Result

The local Nebula source tree was published to the existing public repository
`polar421/Nebula` on `main`. The original remote history and README commit were
preserved without force-push. No release, binary, build directory, or local
configuration directory was uploaded.

The pre-report remote tip is `c2e96b2c4f0a1d98c97ba63eb048ce82e8da1bf9`. This
report is added by the next commit on `main`.

| Commit | Subject | Purpose |
| --- | --- | --- |
| `91592cbccf923c3867b8d2e9ee8f3123ef70b2d6` | Initial commit | Existing remote README; preserved as parent |
| `47cbf4ba242d433c45503aa5fb3d4e9dfa5b5894` | Publish Nebula source, tests, docs, and AI-development README | Main publication (184 files) |
| `e2e024d4e22c222404881364039134051aeda30c` | Track src/core and narrow crash-dump ignore pattern | Fix `core` ignore rule that hid `src/core`; add 4 files |
| `8c9e0f7515c139e944da2b91878590ca87d21b3d` | Use a portable MCP config example in the P2 test | Replace excluded `.agents/mcp.json` test dependency |
| `c2e96b2c4f0a1d98c97ba63eb048ce82e8da1bf9` | Use neutral fixture paths in Phase 7 tests | Replace local username in synthetic test paths |

## Files Uploaded

Before this report, the repository tracks 189 files:

| Area | Files | Notes |
| --- | --- | --- |
| Root | 3 | `CMakeLists.txt`, `README.md`, `.gitignore` |
| `src/` | 145 | Application code, QML, and resources (`app` 11, `audio` 7, `capture` 7, `config` 6, `control` 3, `core` 4, `encode` 6, `engine` 2, `main.cpp` 1, `mcp` 2, `monitor` 4, `output` 12, `overlay` 8, `qml` 32, `resources` 34, `stream` 2, `vr` 4) |
| `docs/` | 16 | Architecture, dependencies, MCP, overlay, phase notes, audits, and verification script |
| `tests/` | 20 | C++ unit tests and Python integration tests |
| `packaging/` | 5 | `PKGBUILD`, local install scripts, MCP config example, desktop entry |

This report adds `docs/qa/github-publication-report.md` (190 tracked files after
the report commit). Executable scripts keep mode `100755`.

README sections verified: About, Features, Platform and Dependencies,
Installation, Project Status, AI Development, and License. The README states
that Nebula is a personal project developed entirely with AI and marks
unfinished or unverified features as such.

## Files Excluded

`.gitignore` excludes build directories, compiled binaries and libraries,
object files, caches, logs, crash dumps, recordings, images, `.env` files,
secret-like files, and machine-specific tool folders. The following local
extras were not committed:

- `build/` and `build-release/`
- `.agents/` (contained a machine-specific MCP configuration with a local executable path)
- `.freebuff/`
- `.cloud-attachments/`
- `tests/__pycache__/`

No `.env`, credential, private key, token file, recording, release artifact, or
compiled binary is tracked. A portable example config was added at
`packaging/mcp-config.example.json` instead of publishing `.agents/mcp.json`.

## Security Checks

- Scanned all tracked files and reachable Git history with `git grep` and
  `git rev-list --objects --all`.
- Searched for API keys, passwords, bearer tokens, private key blocks, cloud
  access key IDs, and common token prefixes. No real credential or secret was
  found; matches are documentation or code that describes secret storage
  (`secret-tool`, `libsecret`) and redaction behavior.
- Searched for local machine paths (`/home/...`, `/run/media/...`, workspace
  paths). Documentation and test fixtures were changed to generic `~`,
  `local workspace`, `/home/user`, or `/run/media/user` paths. No machine
  configuration or private path was published.
- History contains four author commits, all by `polar421
  <onealsonic2011@gmail.com>` (the existing public commit identity). No secret
  blob or forbidden filename appears in reachable history.
- No new license file was added. 100 tracked files declare
  `SPDX-License-Identifier: GPL-3.0-or-later` (79 in `src/`, 19 in `tests/`,
  2 in `packaging/`), and `packaging/PKGBUILD` declares
  `license=('GPL-3.0-or-later')`. There is no standalone `LICENSE` file; the
  README records this fact and the existing declarations.

## Build and Test Verification

A fresh clone of the public repository was built and tested in `/tmp` with:

```sh
git clone --depth 1 https://github.com/polar421/Nebula.git
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNEBULA_BUILD_TESTS=ON -DNEBULA_INSTALL_LOCAL=OFF
cmake --build build -j4
ctest --test-dir build -R '^(p2_contracts|p2_integration|mcp|phase7_unit|phase7_integration)$' --output-on-failure
```

Result on commit `c2e96b2`:

- Clone and release build: exit 0 (222 build steps; `nebula` and test targets linked).
- `phase7_unit`: Passed (0.48 s)
- `p2_contracts`: Passed (0.05 s)
- `mcp`: Passed (10.22 s)
- `phase7_integration`: Passed (16.80 s)
- `p2_integration`: Passed (12.50 s)
- Total: 5/5 selected tests passed in 40.07 s.

The earlier local pre-publication verification passed the full 18/18 CTest
suite, debug and release builds, QML lint, and `python3
docs/audits/verify-audit-docs.py` (23 sections, 181 matrix rows, links and
cross-references resolve).

## Issues Found and Fixed During Verification

1. The first `.gitignore` rule `core` ignored `src/core/`, and the first fresh
   clone failed with `fatal error: core/Core.h: No such file or directory`.
   Fixed in `e2e024d` by narrowing crash-dump patterns to `/core`, `/core.*`,
   `core.[0-9]*`, and `*.core`, and tracking all four `src/core/` files.
2. A fresh-clone `p2_integration` run failed because it read the excluded
   `.agents/mcp.json`. Fixed in `8c9e0f7` with
   `packaging/mcp-config.example.json`, test read-path update, and `docs/MCP.md`
   update.
3. Two Phase 7 test fixtures used a path containing the local username. Fixed
   in `c2e96b2` with `/run/media/user/...`; `phase7_unit` and
   `phase7_integration` passed locally and in the fresh clone.

## Limits of This Verification

- Verification covers building from the public source and the selected tests
  above on the local Linux host. It does not prove runtime behavior on other
  systems or hardware.
- Physical VR hardware and real public streaming destinations were not tested.
  The README marks these and other unfinished features as unverified or not
  implemented, matching the audit records.
- No GitHub Actions workflow, release assets, or pages were configured by this
  publication.
