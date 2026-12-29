# macroduck

> Quackaging your macros

macroduck lets you safely and reliably distribute your precious macros for fun and profit.

![Scrooge McDuck](https://media.giphy.com/media/13yNFN1TlNCjC0/200w.gif)

## Why

`macroduck` is a small CLI and GitHub Action for developing and distributing DuckDB SQL macros as native extensions.

Sharing DuckDB SQL macros has usually meant choosing one of two reasonable, but suboptimal approaches.

1. **Share SQL scripts.** Scripts are easy to publish. Fetching them at runtime depends on live URLs and executes whatever SQL they serve. Running persistent `CREATE MACRO` statements also changes the database and requires a writable connection.
2. **Maintain a C++ extension.** This gives users a native extension binary, but extension authors have to maintain C++ wrappers and a DuckDB build setup alongside their SQL.

`macroduck` fills that gap while DuckDB evolves. Producing a full binary extension just to load a few KB of macro SQL can feel a little heavy-handed, but it comes with real advantages:

- **Author in pure SQL.** Keep macros in `.sql` files and tests in `.test` files. With the prebuilt `macroduck` and `duckdb` CLIs, you can validate and test locally without a C++ compiler. `macroduck` generates the C++ wrapper for DuckDB 2.0+ and the GitHub Actions workflow can compile extensions for multiple platforms.
- **Native distribution model**: Ship a whole library of macros as a single `.duckdb_extension` via DuckDB Community Extensions or your own private repository. Users run `INSTALL` and `LOAD`, and DuckDB fetches the matching binary for their version and platform.
- **Verified signatures and offline execution**: DuckDB verifies cryptographic signatures on load for both Community Extensions and self-signed private repositories, and installed extensions run completely offline with zero runtime HTTP calls. [DuckDB extension distribution](https://duckdb.org/docs/current/extensions/extension_distribution)
- **Clean catalogue guarantees**: Macros register at load time as temporary internal system entries (optionally scoped to a dedicated schema), so they work on read-only databases and leave `.duckdb` files untouched.

## GitHub Action

Add validation and tests for your SQL macro extension to any GitHub Actions workflow. The action downloads the prebuilt `macroduck` CLI (or builds it from source for branches/commits) and the DuckDB CLI automatically. For local authoring, see [Install CLI](#install-cli) and [Quick start](#quick-start).

```yaml
- uses: actions/checkout@v4
- uses: lexvicacom/macroduck@v0.1.0
  with:
    command: check-and-test # or: check | test | description
    duckdb-version: v2.0.1
```

For full multi-platform native extension builds and release publishing, use the [reusable workflow](#private-builds-via-github-actions) instead.

### Inputs

| Input | Default | Description |
| --- | --- | --- |
| `command` | `check-and-test` | Command to run: `check`, `test`, `check-and-test`, or `description`. |
| `path` | `.` | Path to the extension directory. |
| `duckdb-version` | `v2.0.1` | DuckDB CLI version tag (used by `check`, `test`, and `check-and-test`). |
| `extension-path` | `""` | Path to a compiled `.duckdb_extension` binary (optional, for `test` / `check-and-test`). |
| `description-out` | `""` | Output path for `description.yml` (optional, for `description`). |
| `description-ref` | `""` | Override `repo.ref` in `description.yml` (for example, a commit SHA). |
| `description-version` | `""` | Override `extension.version` in `description.yml`. |
| `description-comments` | `"false"` | Include `# EDIT:` submission instructions in `description.yml`. |
| `macroduck-version` | `""` | Release tag of `lexvicacom/macroduck` to download (defaults to the action ref). |

### Outputs

| Output | Description |
| --- | --- |
| `description-path` | Path to the generated `description.yml` when `description-out` is set. |

## Install CLI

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

## Quick start

>[macroduck-demo](https://github.com/lexvicacom/macroduck-demo) is a repo bootstrapped by `macroduck init ...`

Scaffold a new extension directory:

```bash
macroduck init my_macros [--repo your-org-or-github-handle/your-extension] [--maintainer your-github-handle]
cd my_macros
```

By default, `macroduck init` vendors the minimal runtime and CMake files directly into `vendor/macroduck/` (along with `vendor/macroduck/VERSION`), so extension builds have no runtime or `FetchContent` dependency on this repository.

Add your macros to `sql/macros.sql`, write tests in `test/sql/`, and run them against the DuckDB CLI:

```bash
macroduck check .
macroduck test .
```

`check` and `test` require the DuckDB CLI (`duckdb`, or `duckdb.exe` on Windows) on your `PATH`. If it is installed elsewhere, pass `--duckdb <path>`. To run static checks without DuckDB installed, pass `--no-duckdb` to `macroduck check`.

SQL files may only contain `CREATE MACRO`, `CREATE TABLE MACRO`, `COMMENT ON MACRO`, and `COMMENT ON MACRO TABLE` statements (without catalogue prefixes). Use `COMMENT ON MACRO` / `COMMENT ON MACRO TABLE` to populate the `comment` column in `duckdb_functions()` (including on Community Extensions pages). Define overloads in a single comma-separated `CREATE MACRO` statement, and use `--dedicated-schema` (or `DEDICATED_SCHEMA` in CMake) to scope macros to an extension schema.

Edit `macroduck.toml` to specify metadata, target platforms (`excluded_platforms` and `opt_in_platforms`), additional `.sql` files, and SQL examples. If you add extra `.sql` files, list them in both `macroduck.toml` (`sql_files`) and `CMakeLists.txt` (`SQL_FILES`).

[examples/sample_macros](examples/sample_macros) shows scalar macros, default and typed parameters, overloads, composition, and table macros working together.

### Updating vendored files

`macroduck vendor` syncs `vendor/macroduck/` from the currently installed `macroduck` CLI (no network calls). To pull in a newer release:

1. Update the `macroduck` CLI (re-run the installer from [Install CLI](#install-cli)):

   ```bash
   # macOS & Linux
   curl -fsSL https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.sh | sh
   ```

   ```powershell
   # Windows (PowerShell)
   irm https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.ps1 | iex
   ```

2. Run `macroduck vendor` inside your extension repository:

   ```bash
   cd my_macros
   macroduck vendor .
   ```

3. Review the diff (`git diff vendor/macroduck/`), run `macroduck check . && macroduck test .`, and commit the updated files.

> Your `sql/`, `test/`, `macroduck.toml`, `CMakeLists.txt`, and CI workflow are not modified. If `CMakeLists.txt` still uses `FetchContent`, `macroduck vendor` prints the single-line `include(...)` change to switch to the vendored copy.

## Running and distributing extensions

### Local testing

Run `check` and `test` against your SQL during development. To try the compiled extension, download it from your GitHub Release or [build it locally](#compiling-an-extension-locally).

```bash
macroduck test . --extension path/to/my_macros.duckdb_extension
duckdb -unsigned -c "LOAD 'path/to/my_macros.duckdb_extension'; SELECT my_macros_hello('world');"
```

`macroduck test` runs each `.test` block in a fresh `duckdb` CLI invocation against a shared temporary database. Persistent tables and `require` extensions carry across blocks, while session-only state (such as `SET` or `CREATE TEMP TABLE`) does not.

### Private builds via GitHub Actions

The workflow scaffolded by `macroduck init` builds native binaries for Linux, macOS, and Windows (MSVC) by default. For an existing repo, add the reusable workflow to `.github/workflows/ci.yml`:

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

Pull requests and branch pushes run `macroduck check` and `macroduck test` using the DuckDB CLI. Pushing a `v*` tag builds the extension matrix configured in `macroduck.toml` (by default `excluded_platforms = "windows_amd64_mingw;wasm_mvp;wasm_eh;wasm_threads"`, matching the `description.yml` generated for Community Extensions). Edit `excluded_platforms` (for example `""` to re-enable MinGW and WebAssembly) or set `opt_in_platforms` in `macroduck.toml` to change both your CI builds and Community Extensions descriptor together; the `exclude_archs` and `opt_in_archs` workflow inputs can override them per workflow if needed. With `publish_release: true`, the workflow attaches one `<extension>-<duckdb-version>-<platform>.zip` per platform to the GitHub Release, each containing the `<extension>.duckdb_extension` (or `.duckdb_extension.wasm`) binary.

To run checks or generate `description.yml` inside an existing workflow instead, use the [composite action](#github-action).

### Sign your own releases in GitHub Actions

For a private distribution, keep `run_native_build` enabled on tags and leave `publish_release` disabled. Copy the example to `scripts/package_release.py` in your extension repository and run it in a release job after downloading the extension build artifacts. Match the DuckDB version and platform arguments to your build and store your RSA private key in the `DUCKDB_EXTENSION_SIGNING_PK` Actions secret. The script signs and verifies the binaries and stages them for publishing. [Packaging script](examples/package_release.py)

Host the packaged repository tree, including `.well-known/duckdb-extension-repo.json` with the public key. Users register the repository and run `INSTALL` from it by name. DuckDB pins the public key at registration and verifies signatures on load. [DuckDB extension distribution](https://duckdb.org/docs/current/extensions/extension_distribution)

### DuckDB Community Extensions

To publish via `INSTALL ... FROM community`:

1. Generate `description.yml` using whichever route suits you:
   - At init time: `macroduck init my_macros --with-description`
   - At release time, run `macroduck description . --with-comments --out description.yml` from the checkout. When `repo.ref` is `main`, this uses the current Git HEAD commit if available. Pass `--ref <40-char-commit-sha>` to override it.
   - In CI: set `generate_description: true` in `sql_extension.yml` to upload a `description.yml` workflow artifact
2. Check the `# EDIT:` comments and fill in `maintainers`, `repo.github`, `repo.ref` (pinned to a commit SHA), and the `docs` examples.
3. Fork and open a pull request against [duckdb/community-extensions](https://github.com/duckdb/community-extensions) adding `extensions/<name>/description.yml`.

DuckDB's CI builds the extension from source, runs `test/sql/*.test`, signs it with the community key, and publishes it:

```sql
INSTALL my_macros FROM community;
LOAD my_macros;
```

Vendored builds (the `macroduck init` default) are already self-contained for Community Extensions. If you use `--no-vendor` (`FetchContent`), pin `macroduck` in your `CMakeLists.txt` to a tagged release source tarball and its SHA-256 hash.

## How it works

[CMake](cmake/macroduck.cmake) embeds the SQL as raw bytes and generates a wrapper for DuckDB’s standard extension build. At load time, the [runtime](runtime/) parses macro definitions, resolves typed defaults and overloads, and registers temporary macros in the system catalogue. They work with read-only databases and leave database files untouched.

The standalone [CLI](cli/) scaffolds projects, validates and tests macros, and generates Community Extensions descriptors. The [reusable workflow](.github/workflows/sql_extension.yml) and [composite action](action.yml) use release binaries for tags and build the CLI from source for branches or commits.

### Generated `CMakeLists.txt` example

By default, `macroduck init` generates a short `CMakeLists.txt` that includes the vendored `cmake/macroduck.cmake`:

```cmake
cmake_minimum_required(VERSION 3.20)

if(DEFINED MACRODUCK_SOURCE_DIR AND EXISTS "${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
    include("${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
else()
    include("${CMAKE_CURRENT_LIST_DIR}/vendor/macroduck/cmake/macroduck.cmake")
endif()

macroduck_sql_extension(
    NAME my_macros
    VERSION "0.1.0"
    DESCRIPTION "My SQL macros"
    SQL_FILES
    sql/macros.sql
)
```

If you pass `--no-vendor`, the `else()` branch uses `FetchContent` instead to download a release tarball (where you can pin `URL_HASH SHA256=<sha256-from-release-SHA256SUMS.txt>`).

## Compiling an extension locally

With a C++ compiler and CMake installed, run these commands from your extension repo:

```bash
git clone --depth 1 --branch v2.0.1 https://github.com/duckdb/duckdb.git
git clone --depth 1 --branch v2.0-cyanoptera https://github.com/duckdb/extension-ci-tools.git
make release
```

If you already have those checkouts elsewhere, point at them with `DUCKDB_SRCDIR=/path/to/duckdb CI_TOOLS_DIR=/path/to/extension-ci-tools make release`. To build against a local `macroduck` checkout instead of downloading a release tarball, add `EXT_FLAGS="-DMACRODUCK_SOURCE_DIR=/path/to/macroduck"`.

The compiled binary lands at `build/release/extension/my_macros/my_macros.duckdb_extension`.

## Building macroduck from source

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
./build/macroduck --version
```

Requires CMake 3.20+ and a C++20 compiler. Builds derive their version from Git tags or archive metadata. Override it with `-DMACRODUCK_VERSION=0.1.0`. When a DuckDB 2.0+ C++ package is available, `ctest` also compiles and runs the C++ runtime tests (`-DMACRODUCK_BUILD_RUNTIME_TESTS=OFF` to skip).

## License

MIT. See [LICENSE](LICENSE). Let me know if this is useful! ar@phiz.net
