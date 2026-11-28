# xPatch

A small binary delta and patch tool written in C++26. It creates patches from an
old file to a new one and applies them with integrity checks on both ends. It has
no runtime dependencies and no external codec; the Huffman compressor and patch
parser are in-tree.

```
xpatch diff  [--reloc] [--anchored] <old> <new> <patch>
xpatch apply [--reloc] [--fuzzy] <old> <patch> <output> [--undo-out <file>]
xpatch info  <patch>
xpatch map   <old> <new>
xpatch pack  <patch> <update.exe>
```

## Design

`apply` hashes the old file before it writes anything, then checks the output
size and hash after. It rejects unknown opcodes, overlong varints, trailing
bytes and out-of-bounds copies. Output goes to a temp file and replaces the
target only after verification.

File mapping uses Win32 `MapViewOfFile` on Windows and `mmap` on POSIX, with a
read-into-memory fallback. Patch files are little-endian, so they move between
platforms regardless of host byte order.

Buffers are `std::span`, patch fields go through one bounded reader, size
arithmetic is checked, and raw pointer arithmetic stays inside the file-mapping
wrapper. `-DXPATCH_SANITIZERS=ON` enables ASan and UBSan.

The tool needs only the C++26 standard library at runtime. GoogleTest is the one
build-time dependency, fetched automatically unless a local copy is installed.

## Build

Requires CMake 3.28+ and a C++26 compiler. MSVC uses `/std:c++latest` because
CMake 4.4 has no C++26 dialect flag for it yet. GCC and Clang use `-std=c++26`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

On Windows, generate with Visual Studio instead:

```powershell
cmake -S . -B build-win -G "Visual Studio 18 2026" -A x64
cmake --build build-win --config Release
ctest --test-dir build-win -C Release
```

Options: `XPATCH_BUILD_TESTS`, `XPATCH_FETCH_GTEST`, `XPATCH_SANITIZERS`.
`cmake --install build --prefix <dir>` installs the binary and headers.

## Patch format (v2)

The header is 40 bytes and every integer is little-endian:

| Offset | Size | Field |
|-------:|-----:|:------|
| 0 | 4 | magic `"xPCH"` |
| 4 | 2 | version (2) |
| 6 | 1 | flags (reserved, must be 0) |
| 7 | 1 | reserved (0) |
| 8 | 8 | old size |
| 16 | 8 | new size |
| 24 | 8 | FNV-1a 64 hash of old file |
| 32 | 8 | FNV-1a 64 hash of new file |

Ops follow as LEB128 varints:

- `0x00` end
- `0x01` copy: `varint oldOffset`, `varint length`
- `0x02` insert raw: `varint length`, `length` bytes
- `0x03` insert compressed: `varint rawLength`, `varint compressedLength`,
  compressed bytes (canonical Huffman, 256-byte code-length table plus bitstream)

The old `"DIFF"` format from v1 is incompatible.

## How the diff works

The old file is indexed every 8 bytes with a 64-byte rolling polynomial hash,
capped at 4M entries for large files. The new file is scanned byte by byte.
Candidate matches are checked byte for byte, extended backwards, then compared
with the next position. Adjacent copies are coalesced. Insert runs of at least
256 bytes are Huffman-compressed when that saves space; otherwise they stay raw.

## Executable-aware modes

`xpatch map old new` parses PE, ELF and Mach-O headers and prints which sections
changed, including bytes changed inside each section. It is a fast way to see
whether a patch is mostly code, resources or timestamps.

`xpatch diff --reloc` folds x86-64 relative CALL, JMP, Jcc and RIP-relative
operands into their target virtual addresses before diffing. The applier folds
them back after patching, so moving a caller past an unchanged target no longer
breaks the match. `apply --reloc` is selected automatically by a flag in the
patch header, but passing `--reloc` explicitly is harmless.

`xpatch diff --anchored` stores a 16-byte context signature with each COPY.
Strict apply checks the signature at the declared offset. `apply --fuzzy` skips
the old-file hash and searches the supplied file for each signature, so a
locally tweaked or slightly shifted base can still be patched. An ambiguous
signature is rejected.

`apply --undo-out rollback.patch` builds a reverse patch locally while applying.
It costs CPU and 8 bytes of RAM per byte of the old file, but no extra download.

`xpatch pack patch update.exe` appends the patch to `xpatch_stub`, a standalone
applier that prompts for the old file and output path. The result is one file a
user can run without installing the CLI.

## Embedding

`include/xPatch/libxpatch.h` is a C ABI over the C++ core. `xpatch_diff`,
`xpatch_apply` and their `_with` variants work on memory buffers and return 0
or -1. Outputs are released with `xpatch_free`, and `xpatch_last_error` returns
the error text for the calling thread. Link the static `libxpatch` plus a C++
runtime, then wrap those functions from C#, Python or Rust.

`xpatch bench <old> <new>` prints patch size, percentage of the new file and
elapsed time for plain, reloc and anchored modes on the same pair. Run it before
picking flags in CI.

## Limits

- FNV-1a 64 catches accidental corruption. It is not a cryptographic MAC, so
  anyone who can rewrite a patch can rewrite its hashes too. Sign patches if
  tampering matters.
- Literal compression is order-0 Huffman. Text-heavy inserts land around 60-70%
  of raw size; random data falls back to raw bytes.
- The diff aims for reasonable speed and patch size. For smaller patches use
  `zstd --patch-from`, `xdelta3`, `bsdiff` or HDiffPatch.
- Files larger than `size_t` cannot be mapped on a given platform.
- Relocation folding covers common x86-64 opcodes only. There is no ARM64, no
  VEX or EVEX, and cross-module calls with different high address bits are left
  alone. It is a compact subset, not a Courgette replacement.
- Measured on two real builds of xpatch itself (136 KB to 147 KB), `--reloc`
  produced a larger patch than plain diffing: 83,910 bytes against 71,048.
  Converting relative operands to absolute addresses loses the case where both
  caller and target move together and the relative displacement stays the same.
  Do not enable `--reloc` expecting smaller patches until that is redesigned.
- Fuzzy anchors need to be unique in the supplied file. Repetitive data such as
  long runs of identical text can produce ambiguous matches and be rejected.
  The pragmatic fix is a longer anchor or a second signature, neither of which
  is implemented.
- The packed stub links the C runtime statically, so it is around 290 KB on
  Windows rather than the 15-30 KB a no-runtime stub could reach.
- Undo generation allocates 8 bytes per old byte while applying.

## Tests

There are 19 tests covering varints, header endianness, bounded reads, Huffman
round trips and corruption, empty and tiny files, insertions, deletions, shifted
content, 25 seeded random-edit round trips, a 1 MB localized change, wrong-old
rejection and corrupt patch rejection. `python verify.py` runs a 5 MB end-to-end
smoke test against the built binary.

## License

MIT. See [LICENSE](LICENSE).
