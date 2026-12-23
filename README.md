# macroduck

> Dive into a vault of SQL macros without hitting your head on C++ gold.

![Scrooge McDuck](https://media.giphy.com/media/13yNFN1TlNCjC0/200w.gif)

Writing SQL macros in DuckDB is straightforward. Packaging them as a proper DuckDB extension is usually less so: you end up with a C++ wrapper, DuckDB's extension build machinery, and cross-platform CI to keep working.

`macroduck` wraps that plumbing so your extension repo only contains SQL macros and tests. It handles validation, testing, packaging, and GitHub Actions builds for DuckDB 2.0+.

## Install

### macOS & Linux

```bash
curl -fsSL https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.sh | sh
```

This downloads the latest release binary to `~/.local/bin/macroduck` and checks its SHA-256 sum. Set `MACRODUCK_VERSION` (for example `v0.1.0`) or `MACRODUCK_INSTALL_DIR` to customise it.

### Windows (PowerShell)

```powershell
irm https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.ps1 | iex
```

This installs to `%LOCALAPPDATA%\macroduck\bin\macroduck.exe` and checks its SHA-256 sum. Use `$env:MACRODUCK_VERSION` and `$env:MACRODUCK_INSTALL_DIR` to override the defaults.

### Manual download

Every GitHub Release includes prebuilt binaries and `SHA256SUMS.txt`:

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
./build/macroduck --version
```

The version string comes from `git describe --tags` (matching `v[0-9]*`). Untagged checkouts build as `0.0.0-dev+<short-sha>` (with `-dirty` if the tree has uncommitted changes), and source tarballs created with `git archive` read the version from `cmake/git_archival.txt`. You can override it explicitly at configure time with `-DMACRODUCK_VERSION=0.1.0`.

## Quick start

Scaffold a new extension directory:

```bash
macroduck init my_macros --dir ../my_macros --repo owner/my_macros --maintainer your-handle
```

That gives you a small SQL-only repo:

```text
my_macros/
├── sql/macros.sql              # DuckDB SQL macros
├── test/sql/my_macros.test     # SQL logic tests
├── macroduck.toml              # name, version, description, license
├── CMakeLists.txt              # pulls in macroduck
├── Makefile                    # DuckDB extension build entry point
├── extension_config.cmake      # DuckDB extension manifest
└── .github/workflows/ci.yml    # GitHub Actions CI and release workflow
```

Add your macros to `sql/macros.sql`, write tests in `test/sql/`, and run them against the DuckDB CLI:

```bash
macroduck check ../my_macros
macroduck test ../my_macros
```

[examples/sample_macros](examples/sample_macros) shows scalar macros, default and typed parameters, overloads, composition, and table macros working together.

## Running and distributing extensions

### Local and unsigned

While writing macros, you do not need to compile anything:

```bash
macroduck check .
macroduck test .
```

If you do not have a C++ toolchain installed, it is easier to grab the compiled `.duckdb_extension` binary from your repo's release attachments (see the next section). If you want to build it on your own machine instead, see [Compiling an extension locally](#compiling-an-extension-locally).

Once you have a compiled binary, test or load it in unsigned mode:

```bash
macroduck test . --extension path/to/my_macros.duckdb_extension
duckdb -unsigned -c "LOAD 'path/to/my_macros.duckdb_extension'; SELECT my_macros_hello('world');"
```

### Private builds via GitHub Actions

If you want compiled binaries for Linux, macOS, and Windows without installing a C++ toolchain locally, create `.github/workflows/ci.yml` and point it at the reusable workflow:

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
      contents: write # only needed when publish_release is true
    uses: lexvicacom/macroduck/.github/workflows/sql_extension.yml@v0.1.0
    with:
      extension_name: my_macros
      macroduck_ref: v0.1.0
      run_native_build: ${{ github.ref_type == 'tag' }}
      publish_release: ${{ github.ref_type == 'tag' }}
```

Pull requests and branch pushes run `macroduck check` and `macroduck test` using the DuckDB CLI. Pushing a `v*` tag compiles `.duckdb_extension` binaries via `duckdb/extension-ci-tools` and attaches them to the GitHub Release.

To host those internally, copy the release binaries to your own HTTP or S3 bucket so colleagues can run `INSTALL my_macros FROM 'https://internal.example.com/duckdb';`. If your organisation requires signed extensions, sign the binaries with your own key in your release job before uploading them. If you already have a workflow and just want the CLI step, use the composite action directly:

```yaml
- uses: actions/checkout@v4
- uses: lexvicacom/macroduck@v0.1.0
  with:
    command: check-and-test # or: check | test | description
    duckdb-version: v2.0.1
```

### DuckDB Community Extensions

To publish via `INSTALL ... FROM community`:

1. Generate `description.yml` using whichever route suits you:
   - At init time: `macroduck init my_macros --with-description`
   - At release time: `macroduck description . --ref <40-char-commit-sha> --with-comments --out description.yml`
   - In CI: set `generate_description: true` in `sql_extension.yml` to upload a `description-yml` artifact
2. Check the `# EDIT:` comments and fill in `maintainers`, `repo.github`, `repo.ref` (pinned to a commit SHA), and the `docs` examples.
3. Open a pull request against [duckdb/community-extensions](https://github.com/duckdb/community-extensions) adding `extensions/<name>/description.yml`.

DuckDB's CI builds the extension from source, runs `test/sql/*.test`, signs it with the community key, and publishes it:

```sql
INSTALL my_macros FROM community;
LOAD my_macros;
```

For reproducible Community Extensions builds, pin `macroduck` in your `CMakeLists.txt` to a tagged release source tarball and its SHA-256 hash.

## How it works

### CMake SQL embedding

[cmake/macroduck.cmake](cmake/macroduck.cmake) and [cmake/embed_sql.cmake](cmake/embed_sql.cmake) embed every `.sql` file listed in `SQL_FILES` as raw bytes in a generated header, sidestepping compiler string-literal limits and delimiter edge cases. They generate the extension wrapper and pass it to DuckDB's standard static and loadable extension macros. Nothing beyond CMake is needed at configure time, so cross-platform builds behave cleanly on Linux, macOS, Windows, musl, mingw, and Wasm.

### Tiny C++ runtime

[runtime/](runtime/) parses the embedded SQL at load time using DuckDB's built-in parser (targeting DuckDB 2.0). It rejects anything other than `CREATE MACRO` and `CREATE TABLE MACRO` statements, blocks catalog-qualified names, default-binds typed macro parameters so overload resolution works without a `ClientContext`, and merges repeated macro definitions across files. Macros are registered as temporary internal entries in DuckDB's `system` catalog so they work against read-only databases and do not pollute user files.

### Zero-dependency CLI

[cli/](cli/) builds a single standalone binary with no third-party dependencies:

- `macroduck init` scaffolds a SQL-only extension repo (add `--with-description` for a commented `description.yml`).
- `macroduck check` checks `macroduck.toml`, required build files, macro-only rules, and DuckDB syntax.
- `macroduck test` runs `test/sql/*.test` against either raw SQL files or a compiled `.duckdb_extension` via `--extension`.
- `macroduck description` renders a `duckdb/community-extensions` descriptor (`--out`, `--ref`, `--version`, `--with-comments`).
- `macroduck --version` prints the version stamped from git tags at build time.

### GitHub Actions and releases

[action.yml](action.yml), [.github/workflows/sql_extension.yml](.github/workflows/sql_extension.yml), and [.github/workflows/release.yml](.github/workflows/release.yml) cover CI and publishing. On every `v*` tag, `release.yml` builds and publishes prebuilt CLI binaries (`linux-amd64`, `linux-arm64`, `osx-arm64`, `windows-amd64.exe`), a `macroduck-<tag>-src.tar.gz` source tarball, and `SHA256SUMS.txt`. When called against a branch or commit instead of a tag, the workflow and action fall back to building the CLI from source.

### Pinned `CMakeLists.txt` example

Downstream extension repos use a short `CMakeLists.txt` generated by `macroduck init`:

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

## Compiling an extension locally

If you have a C++ compiler and CMake installed and would rather build a `.duckdb_extension` locally than pull it from CI, clone `duckdb` and `extension-ci-tools` alongside your extension and run `make release` like so:

```bash
git clone --depth 1 --branch v2.0.1 https://github.com/duckdb/duckdb.git
git clone --depth 1 --branch v2.0-cyanoptera https://github.com/duckdb/extension-ci-tools.git
make release
```

If you already have those checkouts elsewhere, point at them with `DUCKDB_SRCDIR=/path/to/duckdb CI_TOOLS_DIR=/path/to/extension-ci-tools make release`. To build against a local `macroduck` checkout instead of downloading a release tarball, add `EXT_FLAGS="-DMACRODUCK_SOURCE_DIR=/path/to/macroduck"`.

The compiled binary lands at `build/release/extension/my_macros/my_macros.duckdb_extension`.

## License

MIT. See [LICENSE](LICENSE). Let me know if this is useful! ar@phiz.net
