# LEGAL: replacing the original's fixed tables

Package: legal-clean (C team), 2026-10-26. Owner decision: no data copied from the original in the open tree; the
engine runs SoF without reading SoF.exe. SPEC-145 (import-time extraction) is SUPERSEDED and not implemented.

## Direction table (SPEC-201 App. A, SPEC-014 13)

`engine/src/common/header/om_geodesic.h` (`OM_BuildDirs`, header-only C, used by client, server and Ghoul).
Icosahedron with poles N=(0,0,1), S=(0,0,-1), upper ring U[k]=(r cos 72k, r sin 72k, z), lower ring
D[k]=(r cos(72k+36), r sin(72k+36), -z), z=1/sqrt5, r=2/sqrt5. 20 faces in four bands:

1. (N, U[k], U[k+1]) for k=0..4
2. (U[k+1], D[k], D[k+1]) for k=4,0,1,2,3
3. (D[k], U[k+1], U[k]) for k=0..4
4. (S, D[k+1], D[k]) for k=0..4

Each face (A,B,C) is walked in rows i=0..5: e1=slerp(A,B,i/5), e2=slerp(A,C,i/5), points slerp(e1,e2,j/i), j=0..i.
A point is appended the first time it appears; the two poles are skipped. This yields 250 unit vectors. The layout is
the classic frequency-5 geodesic sphere; the order is chosen so that indices match the protocol's meaning. Checked
against the private appendix (tools/net/om_tables.py --compare-private): same order, max difference 7.75e-7, no
value bit-identical. The Ghoul table is the six axes (+x,-x,+y,-y,+z,-z) followed by these 250.

Effect: a direction sent by an original server decodes to a vector within 1e-6 of what the original shows; the
SHA-256 in SPEC-014 13 and the encoded bits no longer match the original. Model files store indices, not vectors.

## Dictionaries (SPEC-201 App. C, SPEC-203 App. A)

Both dictionaries are empty (`SOF_CS_DICT_SIZE`, `SV_CS_DICT_SIZE`, `kGhoulDictSize` = 0). Writers always use
the literal-string path that already existed; a reader that meets a dictionary code (only an original peer sends
one) reports an error (configstrings) or reads an empty string (Ghoul). Bandwidth cost: a few hundred bytes more
per connection.

## Huffman weights (SPEC-201 App. D)

`OM_HuffWeight`: lowercase letters 100 (eaotinsrlhdc) or 50, '_' 90, '/' and '.' 30, digits 20, uppercase 10,
' ' and '-' 5, others 1. Any weights give a valid code; these favour model and path names.

## Other

- SPEC-202 6.3 move-checksum salt is taken from the generated direction bytes (OpenMerc to OpenMerc only).
- `cl_demo.c`: demo dictionary lookups removed; original demos with dictionary codes do not play.
- Removed generators: `engine/src/ghoul/tools/gen_ghoul_tables.py`, `tools/net/gen_sof_tables.py`.
- Moved to `docs/private/`: SPEC-201 App. A/C/D, SPEC-203 App. A, SPEC-600 2 (descriptor offsets).
- `tools/net/om_tables.py`: Python twin of the generator; `sofnet.py` uses it when docs/private is absent.
- `tools/legal_scan.py`: scans tracked files (or the export with `--export`).

## Tests (2026-10-26)

- Engine x86 Release build (build-LEGAL), game, player and sound modules: built.
- `omghoul_test`: 1240 checks pass, 0 fail. The original-capture string replay now differs in 1735 of 1739
  strings (expected, informational).
- `sofnet.py selftest`: passes with the private tables and with `OM_SOFNET_TABLES=openmerc` (original-only vectors
  skipped).
- `legal_scan.py`: 0 findings; review items listed in docs/LEGAL_NOTES.md.
- In game, D:\Games\OpenMerc-legal-test (no SoF.exe in the folder), tsr1, tests/X1/xrun.ps1 + x1_sweep.cfg, ports
  29680/29681: mode A (original gamex86/player) and mode B (OpenMerc modules) both load the map, render, walk and
  fire, exit code 0; captures in openmerc-data\legal\runs\modeA-tsr1, modeB-tsr1.
- Not tested: play against an original 1.07f server/client (known to be incompatible now).

## OMG2 save-layout review (2026-12-14)

**Classification:** independently verified layout of current public source, not a legal verdict or recovered
historical generation provenance. `game/src/save/save_i386_layout.h` was added in `f0e5eb1` (2026-11-16,
“Load a 32-bit mission save and continue it”) and remains byte-identical to that commit. Its comment attributes
it to Clang record-layout dumps, but no generator, complete invocation or generation log was found in the
public tracked tree/history. This review did not use original binaries, assets or private material.

The records are declared in `game/src/g_local.h`, with entity/player/movement states in `game/src/sof_layout.h`.
Their public-source history includes the initial public commit `70308f8`; that boundary cannot establish earlier
provenance. `save_level.cpp` selects widening only for matching **OMG2** fingerprints and i386 sizes;
`save_records.cpp` copies scalar spans and widens encoded pointer slots. This is openMERC-to-openMERC save
support, not a retail level-save compatibility mode. The 1124-byte entity image is an existing format convention,
not the compiler's entity record size; its current implementation is `ORIG_EDCT` in `save_records.cpp`.

### Reproduce the current-source check

From the repository root, use Python 3 and Clang C++ with **both Linux x86 and x86-64 development headers**.
The tested environment is Debian Clang 19.1.7 on x86-64 Linux. A missing compiler, unavailable target headers or
unsupported environment fails the gate; it does not skip the check. No linked executable or game is required.

```sh
PATH="/usr/bin:/bin:$PATH" /usr/bin/python3 -B tools/verify_save_layout.py
PATH="/usr/bin:/bin:$PATH" /usr/bin/python3 -B tools/test_legal_scan.py
PATH="/usr/bin:/bin:$PATH" /usr/bin/python3 -B tools/legal_scan.py
```

The verifier prints its compiler version, table/input hashes and exact assertion commands. For each of
`--target=i386-pc-linux-gnu` and `--target=x86_64-pc-linux-gnu`, Clang receives a generated assertion translation
unit through stdin with `-x c++ -std=c++17 -I. -fsyntax-only -`. A separate `-MM -MT layout -` invocation checks
the non-system dependency set. This generates **checks**, never a replacement runtime table.

The reviewed table SHA-256 is `32892fe6d627eeacff91846a31399dc375e74ebbdae81934b24515046cb350dd`.
The seven non-system header paths and their combined digest are pinned in `tools/verify_save_layout.py`;
the digest hashes each listed UTF-8 path, NUL, exact file bytes, NUL, in listed order. Even a same-size scalar
type change or comment-only input change requires a fresh review. The dependency list and fingerprints are checked
on every invocation, not cached or automatically refreshed. The compiler and its system headers are trusted
build prerequisites; their versions are not evidence of the original author's environment.

All **455 entries** (197 entity, 202 client, 56 level) are checked against compiler-derived `offsetof`, pointer
classification (including pointer arrays), sizes and copy boundaries. The i386 record sizes are **1176/2384/780**;
x86-64 sizes are **1472/2440/888**. Each ABI runs 1,820 per-entry assertions, plus pointer/record sizes and six
explicit padding checks; i386 also checks the link-hole offsets 128/280. Expected offsets come from the table,
but actual offsets/types/sizes come independently from the public declarations.

Six copy lengths include padding to the next field: `gclient_t.pm_set_team` (64+1), `pm_crouched` (1+2),
`pm_lean_out` (1+3), `pm_rebuild` (1+2), `lean_on` (1+3), and `level_locals_t.materialflags` (26+2).
Those lengths must not be mistaken for field sizes. The checks do not prove complete semantic field coverage,
MSVC equivalence, historical generation or end-to-end save-load correctness. Runtime table bytes and game
behavior were not changed; no game run is claimed for this tooling-only change.

### Gate and regressions

The scanner still inspects the whole file, including markers. Only numeric-table findings for the exact path,
review id, table hash and successfully verified inputs become visible `verified-generated` records, with evidence
in JSON output. Any changed byte, extra array, unknown review id, input drift, missing verifier/compiler or failed
compiler invocation blocks publication. No filename/comment-only exemption or threshold relaxation was added.
The heuristic also now resets its numeric-run accumulator and does not double-classify purely numeric blocks as
generic struct-table reviews. Mixed numeric/string tables still form a single review block. Other third-party,
behavioral-review and export-exclusion policies are unchanged.

Regression tests execute real scanner/compiler processes on temporary public-source fixtures: three repeated
positive scans, repeated separate numeric blocks, altered table offsets/pointer flags/spans, extra arrays,
same-size source-type drift, actual compiler layout/ABI failures, missing tools, marker detection, and the
existing third-party/review/export handling. A nonzero scan requires investigation; do not simply replace hashes
to turn it green. Future input changes need an explicit review of the declarations, checks and scope before the
review record is updated. This record never grants approval to another table.
