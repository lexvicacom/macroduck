# macroduck

Turn plain DuckDB `.sql` macro files into native DuckDB extensions — without writing C++ or installing a local C++ toolchain.

You keep a tiny repository with your SQL macros and tests. `macroduck` handles validation, testing, packaging, and GitHub Actions automation so your macros can run locally, ship privately inside your organization, or be published to DuckDB Community Extensions.

## Install

### macOS & Linux

```bash
curl -fsSL https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.sh | sh
```

By default this downloads the latest release to `~/.local/bin/macroduck` and verifies its SHA-256 checksum. You can customize it with `MACRODUCK_VERSION` (e.g. `v0.1.0`) and `MACRODUCK_INSTALL_DIR`.

### Windows (PowerShell)

```powershell
irm https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.ps1 | iex
```

Installs to `%LOCALAPPDATA%\macroduck\bin\macroduck.exe` and verifies its SHA-256 checksum. Customize with `$env:MACRODUCK_VERSION` and `$env:MACRODUCK_INSTALL_DIR`.

### Manual download

Prebuilt binaries are attached to every GitHub Release along with `SHA256SUMS.txt`:

| Platform | Asset |
| --- | --- |
| Linux x86-64 | `macroduck-linux-amd64` |
| Linux ARM64 | `macroduck-linux-arm64` |
| macOS Apple Silicon | `macroduck-osx-arm64` |
| Windows x86-64 | `macroduck-windows-amd64.exe` |

### Build from source

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Quick start

Scaffold a new extension project:

```bash
macroduck init my_macros --dir ../my_macros --repo owner/my_macros --maintainer your-handle
```

This creates a small SQL-only repo:

```text
my_macros/
├── sql/macros.sql              # your DuckDB SQL macros
├── test/sql/my_macros.test     # SQL tests
├── macroduck.toml              # extension name, version, description, license
├── CMakeLists.txt              # tiny config that pulls in macroduck
├── Makefile                    # DuckDB extension build entry point
├── extension_config.cmake      # DuckDB extension manifest
└── .github/workflows/ci.yml    # GitHub Actions CI & release pipeline
```

Write your macros in `sql/macros.sql`, add tests in `test/sql/`, and run them instantly with the DuckDB CLI:

```bash
macroduck check ../my_macros
macroduck test ../my_macros
```

See [examples/sample_macros](examples/sample_macros) for a working example with scalar macros, default and typed parameters, overloads, macro composition, and table macros.

---

## Choose how you ship

### 1. Local & unsigned (fast development)

While iterating on macros, you don't need to compile anything at all:

```bash
macroduck check .
macroduck test .
```

If you have already compiled a `.duckdb_extension` binary (either locally or downloaded from CI), test and load it directly in unsigned mode:

```bash
macroduck test . --extension path/to/my_macros.duckdb_extension
duckdb -unsigned -c "LOAD 'path/to/my_macros.duckdb_extension'; SELECT my_macros_hello('world');"
```

In Python:

```python
import duckdb

conn = duckdb.connect(config={"allow_unsigned_extensions": "true"})
conn.execute("LOAD 'path/to/my_macros.duckdb_extension'")
```

### 2. Internal / private distribution (GitHub Releases or custom repo)

To build native binaries for Linux, macOS, and Windows without touching C++ locally, let GitHub Actions do it using the reusable workflow in your repo's `.github/workflows/ci.yml`:

```yaml
name: ci

on:
  push:
    branches: [main]
    tags: ['v*']
  pull_request:

jobs:
  extension:
    permissions:
      contents: write # required only when publish_release: true
    uses: lexvicacom/macroduck/.github/workflows/sql_extension.yml@v0.1.0
    with:
      extension_name: my_macros
      macroduck_ref: v0.1.0
      run_native_build: ${{ github.ref_type == 'tag' }}
      publish_release: ${{ github.ref_type == 'tag' }}
```

- **On pull requests and pushes:** runs fast DuckDB CLI checks and tests in seconds.
- **On `v*` tags:** compiles `.duckdb_extension` binaries across platforms using `duckdb/extension-ci-tools` and attaches them to your GitHub Release.
- **Internal hosting & signing:** download those release binaries and serve them from your own HTTP/S3 extension repository so teammates can run `INSTALL my_macros FROM 'https://internal.example.com/duckdb';`. If your organization requires signed extensions, sign the compiled binaries with your own key in your release pipeline before uploading them (you can also use the single-step composite action `uses: lexvicacom/macroduck@v0.1.0` inside an existing signed-release workflow).

```yaml
- uses: actions/checkout@v4
- uses: lexvicacom/macroduck@v0.1.0
  with:
    command: check-and-test # or: check | test | description
    duckdb-version: v2.0.1
```

### 3. DuckDB Community Extensions (`INSTALL ... FROM community`)

When you are ready to share your extension publicly:

1. **Generate `description.yml`** — choose whichever fits your workflow:
   - During project setup: `macroduck init my_macros --with-description`
   - Manually at release time: `macroduck description . --ref <40-char-commit-sha> --with-comments --out description.yml`
   - Automatically in CI: set `generate_description: true` in `sql_extension.yml` (uploads a `description-yml` artifact)
2. **Review the `# EDIT:` hints** — make sure `maintainers`, `repo.github`, `repo.ref` (pinned to a commit SHA), and the `docs` examples are filled in.
3. **Open a PR to [`duckdb/community-extensions`](https://github.com/duckdb/community-extensions)** adding `extensions/<name>/description.yml`.
4. DuckDB's CI builds your extension from source, runs `test/sql/*.test`, signs it with DuckDB's community key, and publishes it. Anyone can then install it with:

```sql
INSTALL my_macros FROM community;
LOAD my_macros;
```

*(For reproducible Community Extensions builds, make sure your `CMakeLists.txt` pins `macroduck` to a tagged release tarball and SHA-256 checksum — see below.)*

---

## How it works

1. **Pure-CMake SQL embedding** ([cmake/macroduck.cmake](cmake/macroduck.cmake), [cmake/embed_sql.cmake](cmake/embed_sql.cmake))
   - Embeds every `.sql` file listed in `SQL_FILES` directly into the compiled extension as raw bytes, avoiding platform string-literal limits and delimiter issues.
   - Generates the DuckDB extension wrapper and hands it to DuckDB's standard static and loadable extension build macros.
   - Needs no Python, Node, or Rust at compile time, so cross-platform builds stay clean across Linux, macOS, Windows, musl, mingw, and Wasm.
2. **Small C++ runtime** ([runtime/](runtime/))
   - Parses the embedded SQL at load time using DuckDB's own SQL parser, rejecting anything other than `CREATE MACRO` statements and catalog-qualified names.
   - Default-binds typed macro parameters on DuckDB v2.0 so overload resolution works properly, and merges repeated definitions for the same macro across files.
   - Registers macros into DuckDB's `system` catalog so they work with read-only databases and never pollute user database files.
3. **Zero-dependency CLI** ([cli/](cli/))
   - `macroduck init` — scaffolds a SQL-only extension repo (optionally with a commented `description.yml` via `--with-description`).
   - `macroduck check` — validates `macroduck.toml`, required build files, macro-only rules, and DuckDB syntax.
   - `macroduck test` — runs `test/sql/*.test` against either raw SQL files or a compiled `.duckdb_extension` (`--extension`).
   - `macroduck description` — outputs a `duckdb/community-extensions` descriptor (`--out`, `--ref`, `--version`, `--with-comments`).
4. **GitHub Actions & release artifacts** ([action.yml](action.yml), [sql_extension.yml](.github/workflows/sql_extension.yml), [release.yml](.github/workflows/release.yml))
   - Provides both a turnkey reusable workflow (`sql_extension.yml`) and a single-step composite action (`action.yml`).
   - `release.yml` builds and publishes prebuilt CLI binaries (`linux-amd64`, `linux-arm64`, `osx-arm64`, `windows-amd64.exe`), an immutable `macroduck-<tag>-src.tar.gz` source tarball, and `SHA256SUMS.txt` on every `v*` tag (with automatic source-build fallback when using a branch or commit).

### Pinned `CMakeLists.txt` example

Downstream extension repos use a small `CMakeLists.txt` like this (generated automatically by `macroduck init`):

```cmake
cmake_minimum_required(VERSION 3.20)

if(DEFINED MACRODUCK_SOURCE_DIR AND EXISTS "${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
    include("${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
else()
    include(FetchContent)
    FetchContent_Declare(
        macroduck
        URL https://github.com/lexvicacom/macroduck/releases/download/v0.1.0/macroduck-v0.1.0-src.tar.gz
        URL_HASH SHA256=<sha256-from-release-SHA256SUMS.txt>
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(macroduck)
endif()

macroduck_sql_extension(
    NAME my_macros
    VERSION "0.1.0"
    DESCRIPTION "My SQL macros"
    SQL_FILES
        sql/macros.sql
)
```

## License

MIT — see [LICENSE](LICENSE).
