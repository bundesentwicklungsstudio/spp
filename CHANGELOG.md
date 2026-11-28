# Changelog

## [Unreleased]

## [1.1.0.0+1-26-11] - 27-11-2026

### Added
- Added support for inline assembly blocks (`runAsm`) directly in S++ source files.
- Added cross-platform support for building and running S++ on Windows.
- Added `uninstall.sh` for clean removal of installed toolchain binaries and standard library files.
- Added SPDX license headers across source files.

### Changed
- Deprecated `stdc` and relocated `stdc:RunC`.
- Updated `install.sh` build and installation steps to match current toolchain layout and console output.

## [1.0.1.0+2-26-11] - 24-11-2026

### Added

* Added path and URL validation to block `../` traversal and arbitrary file overwrite/deletion
* Added recursive descent depth limits and `NULL` node checks in binary expression parsers to prevent stack exhaustion and crashes on malformed input
* Added runtime type guards across stdlib and runtime helpers to prevent union type confusion and null dereferences

### Changes

* Replaced fixed-size GC tables with dynamic checked reallocation
* Replaced fixed-size stack buffers in TOML stringification and config parsing with dynamic buffers, and replaced `strncpy` in `extractDirectory()` with exact length calculations
* Updated `sppJsonAppendEscaped` to escape quotes, backslashes, control characters and non-printable bytes per RFC 8259

### Fixed

* Replaced shell command execution in sppc, spm, and the C runtime with direct `fork()` and `execvp()` calls
* Guarded `sppMul` against integer multiplication wrapping and `SIZE_MAX` allocation overflows during string multiplication

### Security

* Gated some `stdprocess` functions behind `--allow-foreign`

## [1.0.0.0+21-26-11] - 22-11-2026

### Added
- Initial release.